#include "platform/RenderAPI.h"


#if defined(PLATFORM_PSP)
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glu.h>
#ifndef APIENTRY
#define APIENTRY
#endif
#ifndef APIENTRYP
#define APIENTRYP APIENTRY *
#endif
#include <SDL.h>
#else
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

#include <cstdint>
#include <cstdio>
#include <cstring>


#ifndef GL_NEAREST_MIPMAP_LINEAR
#define GL_NEAREST_MIPMAP_LINEAR 0x2702
#endif

#ifndef GL_TEXTURE_BASE_LEVEL
#define GL_TEXTURE_BASE_LEVEL 0x813C
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif

#ifndef GL_RESCALE_NORMAL
#define GL_RESCALE_NORMAL 0x803A
#endif

#ifndef GL_SAMPLES_PASSED_ARB
#define GL_SAMPLES_PASSED_ARB 0x8914
#endif
#ifndef GL_QUERY_RESULT_ARB
#define GL_QUERY_RESULT_ARB 0x8866
#endif
#ifndef GL_QUERY_RESULT_AVAILABLE_ARB
#define GL_QUERY_RESULT_AVAILABLE_ARB 0x8867
#endif

static bool desktopHasOpenGL12()
{
#if PLATFORM_PSP
    return false;
#else
    const char *version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    if (version == nullptr)
        return false;
    int major = 0;
    int minor = 0;
    if (std::sscanf(version, "%d.%d", &major, &minor) != 2)
        return false;
    return major > 1 || (major == 1 && minor >= 2);
#endif
}

#if PLATFORM_PSP
bool renderDrawCaptured(const RenderCapturedMesh& mesh);
bool renderCaptureInterleaved(const RenderInterleavedMesh& mesh, RenderCapturedMesh& out, bool append = false);

enum class PspDisplayCmdType : std::uint8_t
{
    DrawCaptured,
    PushMatrix,
    PopMatrix,
    Translate,
    Scale,
    Rotate,
    Color4f,
    BindTexture,
    CallList
};

struct PspDisplayCmd
{
    PspDisplayCmdType type;
    union {
        struct { float x, y, z; } translate;
        struct { float x, y, z; } scale;
        struct { float angle, x, y, z; } rotate;
        struct { float r, g, b, a; } color;
        int integer;
        std::uint32_t meshIndex;
    } data;
};

struct PspDisplayList
{
    std::vector<PspDisplayCmd> commands;
    std::vector<RenderCapturedMesh> meshes;
    bool inUse = false;
    // Lazily-resolved "primary texture" (first BindTexture command). Used by
    // RenderList to batch sections by texture; validated on list rebuild.
    int texCache = 0;
    bool texCacheValid = false;

    void clear()
    {
        for (auto& m : meshes)
            renderReleaseCapturedVbo(m);
        std::vector<PspDisplayCmd>().swap(commands);
        std::vector<RenderCapturedMesh>().swap(meshes);
        inUse = false;
        texCache = 0;
        texCacheValid = false;
    }
};

static std::vector<PspDisplayList> s_pspLists;
static int s_pspCurrentRecordingList = 0;
#endif

// Runtime GL entry-point loader. PSP uses SDL's loader; desktop uses GLFW.
static void *getProcEither(const char *arbName, const char *coreName)
{
#if PLATFORM_PSP
	void *f = SDL_GL_GetProcAddress(arbName);
	if (!f) f = SDL_GL_GetProcAddress(coreName);
	return f;
#else
	// glfwGetProcAddress returns a function pointer rather than the void*
	// SDL_GL_GetProcAddress used to; the reinterpret_cast is the usual
	// pointer-to-void* extension every desktop compiler accepts.
	void *f = reinterpret_cast<void *>(glfwGetProcAddress(arbName));
	if (!f) f = reinterpret_cast<void *>(glfwGetProcAddress(coreName));
	return f;
#endif
}

static bool glExtensionSupportedShim(const char *name)
{
#if PLATFORM_PSP
	return SDL_GL_ExtensionSupported(name) == SDL_TRUE;
#else
	return glfwExtensionSupported(name) == GLFW_TRUE;
#endif
}

static void activeTextureCompat(GLenum texture)
{
	using Function = void (APIENTRYP)(GLenum);
	static Function function = reinterpret_cast<Function>(getProcEither("glActiveTextureARB", "glActiveTexture"));
	if (function) function(texture);
}

static void clientActiveTextureCompat(GLenum texture)
{
	using Function = void (APIENTRYP)(GLenum);
	static Function function = reinterpret_cast<Function>(getProcEither("glClientActiveTextureARB", "glClientActiveTexture"));
	if (function) function(texture);
}

static void multiTexCoord2fCompat(GLenum texture, GLfloat u, GLfloat v)
{
	using Function = void (APIENTRYP)(GLenum, GLfloat, GLfloat);
	static Function function = reinterpret_cast<Function>(getProcEither("glMultiTexCoord2fARB", "glMultiTexCoord2f"));
	if (function) function(texture, u, v);
}

void glGenQueriesARB(GLsizei count, GLuint *queries)
{
	using Function = void (APIENTRYP)(GLsizei, GLuint *);
	static Function function = reinterpret_cast<Function>(getProcEither("glGenQueriesARB", "glGenQueries"));
	if (function) function(count, queries);
	else for (GLsizei i = 0; i < count; ++i) queries[i] = 0;
}

void glBeginQueryARB(GLenum target, GLuint query)
{
	using Function = void (APIENTRYP)(GLenum, GLuint);
	static Function function = reinterpret_cast<Function>(getProcEither("glBeginQueryARB", "glBeginQuery"));
	if (function) function(target, query);
}

void glEndQueryARB(GLenum target)
{
	using Function = void (APIENTRYP)(GLenum);
	static Function function = reinterpret_cast<Function>(getProcEither("glEndQueryARB", "glEndQuery"));
	if (function) function(target);
}

void glGetQueryObjectuivARB(GLuint query, GLenum parameter, GLuint *value)
{
	using Function = void (APIENTRYP)(GLuint, GLenum, GLuint *);
	static Function function = reinterpret_cast<Function>(getProcEither("glGetQueryObjectuivARB", "glGetQueryObjectuiv"));
	if (function) function(query, parameter, value);
	// Fail-OPEN: sin soporte de query -> disponible y "paso 1 sample" (visible),
	// nunca 0 (que marcaria todo como ocluido y borraria el mundo).
	else *value = 1u;
}


#if PLATFORM_PSP
// Forward-declared PSP state caches (defined below in PSP block).
static int s_clTex2D_cache = -1;
static inline void pspInvalidateTex2DCache(){ s_clTex2D_cache = -1; }
static int s_pspCullFace = -1;
static int s_pspAlphaTest = -1;
static int s_pspBlend = -1;
static int s_pspDepthTest = -1;
static int s_pspFog = -1;
static int s_pspLighting = -1;
static int s_pspDepthMask = -1;
static int s_pspBlendSrc = -1;
static int s_pspBlendDst = -1;
static int s_pspDepthFunc = -1;
static int s_pspAlphaFunc = -1;
static float s_pspAlphaRef = -1.0f;
static int s_pspCullMode = -1;

static inline void pspResetStateCache()
{
    s_clTex2D_cache = -1;
    s_pspCullFace = s_pspAlphaTest = s_pspBlend = s_pspDepthTest = s_pspFog = s_pspLighting = -1;
    s_pspDepthMask = -1;
    s_pspBlendSrc = s_pspBlendDst = -1;
    s_pspDepthFunc = s_pspAlphaFunc = -1;
    s_pspAlphaRef = -1.0f;
    s_pspCullMode = -1;
}
#endif

void renderEnable(RenderCapability capability)
{
    switch (capability)
    {
        case RenderCapability::Texture2D:
            glEnable(GL_TEXTURE_2D);
#if PLATFORM_PSP
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
            pspInvalidateTex2DCache();
#endif
            break;
#if !PLATFORM_PSP
        case RenderCapability::ColorMaterial: glEnable(GL_COLOR_MATERIAL); break;
#else
        case RenderCapability::ColorMaterial: break;
#endif
#if PLATFORM_PSP
        case RenderCapability::CullFace:  if (s_pspCullFace != 1)  { s_pspCullFace = 1;  glEnable(GL_CULL_FACE); } break;
        case RenderCapability::AlphaTest: if (s_pspAlphaTest != 1) { s_pspAlphaTest = 1; glEnable(GL_ALPHA_TEST); } break;
        case RenderCapability::Blend:     if (s_pspBlend != 1)     { s_pspBlend = 1;     glEnable(GL_BLEND); } break;
        case RenderCapability::DepthTest: if (s_pspDepthTest != 1) { s_pspDepthTest = 1; glEnable(GL_DEPTH_TEST); } break;
        case RenderCapability::Fog:       if (s_pspFog != 1)       { s_pspFog = 1;       glEnable(GL_FOG); } break;
        case RenderCapability::Lighting:  if (s_pspLighting != 1)  { s_pspLighting = 1;  glEnable(GL_LIGHTING); } break;
#else
        case RenderCapability::CullFace: glEnable(GL_CULL_FACE); break;
        case RenderCapability::AlphaTest: glEnable(GL_ALPHA_TEST); break;
        case RenderCapability::Blend: glEnable(GL_BLEND); break;
        case RenderCapability::DepthTest: glEnable(GL_DEPTH_TEST); break;
        case RenderCapability::Fog: glEnable(GL_FOG); break;
        case RenderCapability::Lighting: glEnable(GL_LIGHTING); break;
#endif
        case RenderCapability::Normalize: glEnable(GL_NORMALIZE); break;
#if !PLATFORM_PSP
        case RenderCapability::RescaleNormal: glEnable(GL_RESCALE_NORMAL); break;
#else
        case RenderCapability::RescaleNormal: break;
#endif
        case RenderCapability::Light0: glEnable(GL_LIGHT0); break;
        case RenderCapability::Light1: glEnable(GL_LIGHT1); break;
#if !PLATFORM_PSP
        case RenderCapability::PolygonOffsetFill: glEnable(GL_POLYGON_OFFSET_FILL); break;
#else
        case RenderCapability::PolygonOffsetFill: break;
#endif
    }
}

void renderDisable(RenderCapability capability)
{
    switch (capability)
    {
        case RenderCapability::Texture2D:
            glDisable(GL_TEXTURE_2D);
#if PLATFORM_PSP
            pspInvalidateTex2DCache(); // see renderEnable(Texture2D)
#endif
            break;
#if !PLATFORM_PSP
        case RenderCapability::ColorMaterial: glDisable(GL_COLOR_MATERIAL); break;
#else
        case RenderCapability::ColorMaterial: break;
#endif
#if PLATFORM_PSP
        case RenderCapability::CullFace:  if (s_pspCullFace != 0)  { s_pspCullFace = 0;  glDisable(GL_CULL_FACE); } break;
        case RenderCapability::AlphaTest: if (s_pspAlphaTest != 0) { s_pspAlphaTest = 0; glDisable(GL_ALPHA_TEST); } break;
        case RenderCapability::Blend:     if (s_pspBlend != 0)     { s_pspBlend = 0;     glDisable(GL_BLEND); } break;
        case RenderCapability::DepthTest: if (s_pspDepthTest != 0) { s_pspDepthTest = 0; glDisable(GL_DEPTH_TEST); } break;
        case RenderCapability::Fog:       if (s_pspFog != 0)       { s_pspFog = 0;       glDisable(GL_FOG); } break;
        case RenderCapability::Lighting:  if (s_pspLighting != 0)  { s_pspLighting = 0;  glDisable(GL_LIGHTING); } break;
#else
        case RenderCapability::CullFace: glDisable(GL_CULL_FACE); break;
        case RenderCapability::AlphaTest: glDisable(GL_ALPHA_TEST); break;
        case RenderCapability::Blend: glDisable(GL_BLEND); break;
        case RenderCapability::DepthTest: glDisable(GL_DEPTH_TEST); break;
        case RenderCapability::Fog: glDisable(GL_FOG); break;
        case RenderCapability::Lighting: glDisable(GL_LIGHTING); break;
#endif
        case RenderCapability::Normalize: glDisable(GL_NORMALIZE); break;
#if !PLATFORM_PSP
        case RenderCapability::RescaleNormal: glDisable(GL_RESCALE_NORMAL); break;
#else
        case RenderCapability::RescaleNormal: break;
#endif
        case RenderCapability::Light0: glDisable(GL_LIGHT0); break;
        case RenderCapability::Light1: glDisable(GL_LIGHT1); break;
#if !PLATFORM_PSP
        case RenderCapability::PolygonOffsetFill: glDisable(GL_POLYGON_OFFSET_FILL); break;
#else
        case RenderCapability::PolygonOffsetFill: break;
#endif
    }
}

void renderBlendFunc(RenderBlendFactor source, RenderBlendFactor destination)
{
    auto glFactor = [](RenderBlendFactor factor) -> GLenum
    {
        switch (factor)
        {
            case RenderBlendFactor::Zero: return GL_ZERO;
            case RenderBlendFactor::One: return GL_ONE;
            case RenderBlendFactor::SrcColor: return GL_SRC_COLOR;
            case RenderBlendFactor::OneMinusSrcColor: return GL_ONE_MINUS_SRC_COLOR;
            case RenderBlendFactor::SrcAlpha: return GL_SRC_ALPHA;
            case RenderBlendFactor::OneMinusSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
            case RenderBlendFactor::DstAlpha: return GL_DST_ALPHA;
            case RenderBlendFactor::OneMinusDstAlpha: return GL_ONE_MINUS_DST_ALPHA;
            case RenderBlendFactor::DstColor: return GL_DST_COLOR;
            case RenderBlendFactor::OneMinusDstColor: return GL_ONE_MINUS_DST_COLOR;
        }
        return GL_ONE;
    };
#if PLATFORM_PSP
    const int s = static_cast<int>(source);
    const int d = static_cast<int>(destination);
    if (s_pspBlendSrc == s && s_pspBlendDst == d)
        return;
    s_pspBlendSrc = s;
    s_pspBlendDst = d;
#endif
    glBlendFunc(glFactor(source), glFactor(destination));
}

void renderDepthMask(bool enabled)
{
#if PLATFORM_PSP
    const int val = enabled ? 1 : 0;
    if (s_pspDepthMask == val)
        return;
    s_pspDepthMask = val;
#endif
    glDepthMask(enabled ? GL_TRUE : GL_FALSE);
}

void renderDepthFunc(RenderCompare function)
{
    auto glCompare = [](RenderCompare compare) -> GLenum
    {
        switch (compare)
        {
            case RenderCompare::Never: return GL_NEVER;
            case RenderCompare::Less: return GL_LESS;
            case RenderCompare::Equal: return GL_EQUAL;
            case RenderCompare::LessEqual: return GL_LEQUAL;
            case RenderCompare::Greater: return GL_GREATER;
            case RenderCompare::NotEqual: return GL_NOTEQUAL;
            case RenderCompare::GreaterEqual: return GL_GEQUAL;
            case RenderCompare::Always: return GL_ALWAYS;
        }
        return GL_ALWAYS;
    };
#if PLATFORM_PSP
    const int fn = static_cast<int>(function);
    if (s_pspDepthFunc == fn)
        return;
    s_pspDepthFunc = fn;
#endif
    glDepthFunc(glCompare(function));
}

void renderAlphaFunc(RenderCompare function, float reference)
{
    auto glCompare = [](RenderCompare compare) -> GLenum
    {
        switch (compare)
        {
            case RenderCompare::Never: return GL_NEVER;
            case RenderCompare::Less: return GL_LESS;
            case RenderCompare::Equal: return GL_EQUAL;
            case RenderCompare::LessEqual: return GL_LEQUAL;
            case RenderCompare::Greater: return GL_GREATER;
            case RenderCompare::NotEqual: return GL_NOTEQUAL;
            case RenderCompare::GreaterEqual: return GL_GEQUAL;
            case RenderCompare::Always: return GL_ALWAYS;
        }
        return GL_ALWAYS;
    };
#if PLATFORM_PSP
    const int fn = static_cast<int>(function);
    if (s_pspAlphaFunc == fn && s_pspAlphaRef == reference)
        return;
    s_pspAlphaFunc = fn;
    s_pspAlphaRef = reference;
#endif
    glAlphaFunc(glCompare(function), reference);
}

void renderCullFace(RenderFace face)
{
#if PLATFORM_PSP
    const int m = static_cast<int>(face);
    if (s_pspCullMode == m)
        return;
    s_pspCullMode = m;
#endif
    switch (face)
    {
        case RenderFace::Front: glCullFace(GL_FRONT); break;
        case RenderFace::Back: glCullFace(GL_BACK); break;
        case RenderFace::FrontAndBack: glCullFace(GL_FRONT_AND_BACK); break;
    }
}

void renderColorMask(bool red, bool green, bool blue, bool alpha)
{
    glColorMask(red ? GL_TRUE : GL_FALSE, green ? GL_TRUE : GL_FALSE, blue ? GL_TRUE : GL_FALSE, alpha ? GL_TRUE : GL_FALSE);
}

#if PLATFORM_PSP
#include <unordered_map>
#include <algorithm>
namespace
{
struct PspTexInfo { int srcW = 0; int srcH = 0; int potW = 0; int potH = 0; };
static std::unordered_map<GLuint, PspTexInfo> s_pspTexInfo;
static GLuint s_pspBoundTexture = 0;

// ── PSP client-state cache ─────────────────────────────────────────────────
// gl{Enable,Disable}ClientState + glBindTexture are surprisingly expensive on
// PSPGL: each call re-derives the GE state. renderDrawInterleaved is the ONLY
// place that touches client states in this backend, so caching them here is
// safe. Cache is invalidated whenever a non-interleaved path could disturb
// the state (renderEnable/renderDisable of GL_TEXTURE_2D).
//
// State: -1 = unknown, 0 = disabled, 1 = enabled.
static int& s_clTex2D = s_clTex2D_cache;
static int s_clTexCoord = -1;
static int s_clColor = -1;
static bool s_pspColorDirty = false;
static int s_clNormal = -1;
static int s_clVertex = -1;

static void pspSetTex2D(bool on)
{
    if (s_clTex2D != static_cast<int>(on))
    {
        if (on) glEnable(GL_TEXTURE_2D); else glDisable(GL_TEXTURE_2D);
        s_clTex2D = static_cast<int>(on);
    }
}
static void pspSetClientState(GLenum cap, int& state, bool on)
{
    if (state != static_cast<int>(on))
    {
        if (on) glEnableClientState(cap); else glDisableClientState(cap);
        state = static_cast<int>(on);
    }
}

// Per-frame draw statistics, reset each frame by the caller
// (ClientProfilerBackend) so the [PSP PERF]/[PSP DRAW] lines can report them.
static unsigned int s_pspDrawCount = 0;
static unsigned int s_pspVertexCount = 0;
static unsigned int s_pspBindCount = 0;
static bool s_pspUvScaled = false;

static inline void pspSwizzleRgbaToAbgr(unsigned char* data, std::size_t pixelCount)
{
    for (std::size_t i = 0; i < pixelCount; ++i)
    {
        unsigned char* p = data + i * 4;
        std::swap(p[0], p[2]);
    }
}
}
#endif

#if PLATFORM_PSP
// Global-scope (external linkage) so ClientProfilerBackend_PSP.cpp can link
// against these via its own extern declarations.
void pspRenderGetStats(unsigned int& draws, unsigned int& verts, unsigned int& binds)
{
    draws = s_pspDrawCount;
    verts = s_pspVertexCount;
    binds = s_pspBindCount;
}
void pspRenderResetStats()
{
    s_pspDrawCount = 0;
    s_pspVertexCount = 0;
    s_pspBindCount = 0;
}
#endif

void renderBindTexture(int texture)
{
#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0)
    {
        PspDisplayCmd cmd;
        cmd.type = PspDisplayCmdType::BindTexture;
        cmd.data.integer = texture;
        s_pspLists[s_pspCurrentRecordingList].commands.push_back(cmd);
        return;
    }
    // Skip redundant binds: terrain sections overwhelmingly share the same
    // atlas, so consecutive draws usually bind the same texture. Only real
    // glBindTexture calls are counted so [PSP DRAW] shows the cache's effect.
    if (s_pspBoundTexture != static_cast<GLuint>(texture))
    {
        s_pspBoundTexture = static_cast<GLuint>(texture);
        ++s_pspBindCount;
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    }
    return;
#endif
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
#if PLATFORM_PSP
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
#endif
}

void renderSetActiveTextureUnit(int textureUnit)
{
#if PLATFORM_PSP
    // PSPGL exposes only one fixed-function texture unit reliably.
    if (textureUnit != 0x84C0 && textureUnit != 0)
        return;
#endif
    activeTextureCompat(static_cast<GLenum>(textureUnit));
}

void renderSetClientActiveTextureUnit(int textureUnit)
{
#if PLATFORM_PSP
    if (textureUnit != 0x84C0 && textureUnit != 0)
        return;
#endif
    clientActiveTextureCompat(static_cast<GLenum>(textureUnit));
}

void renderSetMultiTextureCoord(int textureUnit, float u, float v)
{
#if PLATFORM_PSP
    if (textureUnit != 0x84C0 && textureUnit != 0)
        return;
#endif
    multiTexCoord2fCompat(static_cast<GLenum>(textureUnit), u, v);
}

void renderSetLightmapColors(const std::uint32_t* colors, int count)
{
    (void)colors;
    (void)count;
}

void renderColor4f(float r, float g, float b, float a)
{
#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0)
    {
        PspDisplayCmd cmd;
        cmd.type = PspDisplayCmdType::Color4f;
        cmd.data.color.r = r;
        cmd.data.color.g = g;
        cmd.data.color.b = b;
        cmd.data.color.a = a;
        s_pspLists[s_pspCurrentRecordingList].commands.push_back(cmd);
        return;
    }
#endif
#if PLATFORM_PSP
    s_pspColorDirty = false;
#endif
    glColor4f(r, g, b, a);
}

void renderColor3f(float r, float g, float b)
{
#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0)
    {
        renderColor4f(r, g, b, 1.0f);
        return;
    }
#endif
#if PLATFORM_PSP
    s_pspColorDirty = false;
#endif
    glColor3f(r, g, b);
}

void renderNormal3f(float x, float y, float z)
{
    glNormal3f(x, y, z);
}

void renderGenerateTextures(int count, int *textures)
{
    if (count <= 0 || textures == nullptr)
        return;
    glGenTextures(static_cast<GLsizei>(count), reinterpret_cast<GLuint *>(textures));
}

void renderDeleteTextures(int count, const int *textures)
{
    if (count <= 0 || textures == nullptr)
        return;
#if PLATFORM_PSP
    for (int i = 0; i < count; ++i)
        s_pspTexInfo.erase(static_cast<GLuint>(textures[i]));
#endif
    glDeleteTextures(static_cast<GLsizei>(count), reinterpret_cast<const GLuint *>(textures));
}

void renderTextureSubImageRgba(int level, int x, int y, int width, int height, const void *pixels)
{
#if PLATFORM_PSP
    if (pixels == nullptr || width <= 0 || height <= 0)
        return;
    auto it = s_pspTexInfo.find(s_pspBoundTexture);
    if (it != s_pspTexInfo.end())
    {
        const PspTexInfo &ti = it->second;
        if (ti.srcW > 0 && ti.srcH > 0 && (ti.srcW != ti.potW || ti.srcH != ti.potH))
        {
            const int nx = (x * ti.potW) / ti.srcW;
            const int ny = (y * ti.potH) / ti.srcH;
            int nw = ((x + width) * ti.potW + ti.srcW - 1) / ti.srcW - nx;
            int nh = ((y + height) * ti.potH + ti.srcH - 1) / ti.srcH - ny;
            if (nw < 1) nw = 1;
            if (nh < 1) nh = 1;
            std::vector<unsigned char> resampled(static_cast<std::size_t>(nw) * nh * 4u);
            const unsigned char *src = static_cast<const unsigned char *>(pixels);
            for (int ry = 0; ry < nh; ++ry)
            {
                const int sy = (ry * height) / nh;
                for (int rx = 0; rx < nw; ++rx)
                {
                    const int sx = (rx * width) / nw;
                    const std::size_t si = (static_cast<std::size_t>(sy) * width + sx) * 4u;
                    const std::size_t di = (static_cast<std::size_t>(ry) * nw + rx) * 4u;
                    std::memcpy(resampled.data() + di, src + si, 4u);
                }
            }
            glTexSubImage2D(GL_TEXTURE_2D, level, nx, ny, nw, nh, GL_RGBA, GL_UNSIGNED_BYTE, resampled.data());
            return;
        }
    }
    glTexSubImage2D(GL_TEXTURE_2D, level, x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    return;
#else
    glTexSubImage2D(GL_TEXTURE_2D, level, x, y, width, height,
                    GL_RGBA, GL_UNSIGNED_BYTE, pixels);
#endif
}

// Specifies one mip level of the bound texture from tightly packed RGBA8.
//
// The desktop internal format stays GL_RGBA -- the third glTexImage2D argument
// is what decides the uploaded cost, and a desktop driver stores that as 32 bits
// per texel. The console backends pick their own storage (PS2: CT16, or PSMT8
// plus a CT16 CLUT when PS2_ENABLE_PSMT8 is on), which is why they take the
// pixels rather than a format enum.
static inline unsigned int pspNextPot(unsigned int v)
{
    if (v <= 1) return 1;
    v--;
    v |= v >> 1; v |= v >> 2; v |= v >> 4; v |= v >> 8; v |= v >> 16;
    v++;
    if (v > 256) v = 256; // VRAM pressure on PSP: prefer 256
    return v;
}

static inline unsigned short rgba8To4444(unsigned char r, unsigned char g, unsigned char b, unsigned char a)
{
    return (unsigned short)(((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (a >> 4));
}

void renderTextureImageRgba(int level, int width, int height, const void *pixels)
{
#if PLATFORM_PSP
    // PSPGL requires POT textures (<=512). Pad NPOT into POT so UVs remain valid.
    const unsigned int potW = pspNextPot(static_cast<unsigned int>(width > 0 ? width : 1));
    const unsigned int potH = pspNextPot(static_cast<unsigned int>(height > 0 ? height : 1));
    const bool needsPad = (potW != static_cast<unsigned int>(width) || potH != static_cast<unsigned int>(height));

    // PSPGL path: upload POT texture. For NPOT, resample to POT to keep UVs valid
    // without per-draw matrix scaling. This is CPU cost at load time, acceptable on PSP.
    //
    // Use RGBA/UNSIGNED_BYTE for compatibility. 4-4-4-4 saves VRAM but has produced
    // black/white checker/missing textures on some PSPGL paths; correctness first.
    auto uploadRgba8888 = [&](int w, int h, const unsigned char* src) {
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     src ? src : nullptr);
    };

    if (needsPad)
    {
        std::vector<unsigned char> resampled(static_cast<std::size_t>(potW) * potH * 4u, 0);
        const unsigned char *src = static_cast<const unsigned char *>(pixels);
        if (src)
        {
            for (unsigned int y = 0; y < potH; ++y)
            {
                unsigned int sy = (y * (unsigned int)height) / potH;
                if (sy >= (unsigned int)height) sy = height - 1;
                for (unsigned int x = 0; x < potW; ++x)
                {
                    unsigned int sx = (x * (unsigned int)width) / potW;
                    if (sx >= (unsigned int)width) sx = width - 1;
                    size_t si = (static_cast<size_t>(sy) * width + sx) * 4u;
                    size_t di = (static_cast<size_t>(y) * potW + x) * 4u;
                    resampled[di+0]=src[si+0]; resampled[di+1]=src[si+1]; resampled[di+2]=src[si+2]; resampled[di+3]=src[si+3];
                }
            }
        }
        if (level == 0 && s_pspBoundTexture != 0)
            s_pspTexInfo[s_pspBoundTexture] = PspTexInfo{width, height, static_cast<int>(potW), static_cast<int>(potH)};
        uploadRgba8888(static_cast<int>(potW), static_cast<int>(potH), resampled.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        return;
    }

    if (level == 0 && s_pspBoundTexture != 0)
        s_pspTexInfo[s_pspBoundTexture] = PspTexInfo{width, height, width, height};
    uploadRgba8888(width, height, static_cast<const unsigned char*>(pixels));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return;
#endif
    glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, width, height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels);
#if PLATFORM_PSP
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
#endif
}

// Only the desktop backend maps these one-to-one onto texture state. The Wii
// takes all three in wii_native_texture_begin_upload, before any level exists,
// so there is nothing left to program by the time this is called; the PS2
// resolves wrap per primitive from the UV bounds instead of per texture. See
// ps2_texture_set_parameters for why that is the better answer there.
void renderTextureParameters(bool blur, bool mipmaps, bool clamp)
{
#if PLATFORM_PSP
    // Pixel-art textures must stay NEAREST on PSP; LINEAR blurs blocks and
    // creates white/transparent halos on cutout alpha edges (leaves, grass).
    (void)mipmaps;
    const GLenum filter = blur ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, clamp ? GL_CLAMP : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, clamp ? GL_CLAMP : GL_REPEAT);
#else
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    blur ? GL_LINEAR : (mipmaps ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, blur ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, clamp ? GL_CLAMP : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, clamp ? GL_CLAMP : GL_REPEAT);
#endif
}

void renderApplyTextureQuality(bool blur, int mipmapLevel, bool mipmapLinear, int anisotropy)
{
#if PLATFORM_PSP
    // PSPGL: keep nearest filtering for pixel art; respect blur when requested.
    (void)mipmapLevel;
    (void)mipmapLinear;
    (void)anisotropy;
    const GLenum filter = blur ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    // Preserve GL_REPEAT / GL_CLAMP set by renderTextureParameters() just prior.
#else
    GLenum minFilter = blur ? GL_LINEAR : GL_NEAREST;
    if (mipmapLevel > 0)
    {
        if (blur)
            minFilter = GL_LINEAR_MIPMAP_LINEAR;
        else
            minFilter = mipmapLinear ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, blur ? GL_LINEAR : GL_NEAREST);
    // Only the selected chain is uploaded. Clamp sampling to that chain so a
    // texture does not become incomplete by implicitly requiring lower levels.
    if (desktopHasOpenGL12())
    {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mipmapLevel > 0 ? mipmapLevel : 0);
    }

    if (glExtensionSupportedShim("GL_EXT_texture_filter_anisotropic"))
    {
        GLfloat maximum = 1.0f;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maximum);
        const GLfloat requested = static_cast<GLfloat>(anisotropy < 1 ? 1 : anisotropy);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                        requested < maximum ? requested : maximum);
    }
#endif
}

int renderGetMaxAnisotropy()
{
    if (!glExtensionSupportedShim("GL_EXT_texture_filter_anisotropic"))
        return 1;
    GLfloat maximum = 1.0f;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maximum);
    return maximum > 1.0f ? static_cast<int>(maximum) : 1;
}

int renderGetMaxSamples()
{
    // The default framebuffer's actual sample count, read back through the
    // GL 1.3 multisample queries — GLFW degrades the requested GLFW_SAMPLES
    // hint itself when the format is unavailable (see GLContext.cpp), so
    // this reports what was really created.
    int buffers = 0;
    int samples = 0;
    glGetIntegerv(GL_SAMPLE_BUFFERS, &buffers);
    glGetIntegerv(GL_SAMPLES, &samples);
    return buffers > 0 && samples > 0 ? samples : 0;
}

bool renderTextureBeginUpload(int, int, int, int, bool, bool, bool, bool) { return true; }
bool renderTextureIsValid(int texture) { return texture > 0; }
static float s_fogDensity = -1.0f, s_fogStart = -1.0f, s_fogEnd = -1.0f;
static GLint s_fogModeVal = -1;
static GLint s_fogDistModeVal = -1;
static float s_fogColorCache[4] = {-1,-1,-1,-1};
void renderResetResources()
{
#if PLATFORM_PSP
    s_pspCurrentRecordingList = 0;
    for (auto& dl : s_pspLists)
    {
        dl.clear();
    }
    s_pspLists.clear();
    s_pspTexInfo.clear();
    s_pspBoundTexture = 0;
    pspResetStateCache();
#endif
    s_fogDensity = s_fogStart = s_fogEnd = -1.0f;
    s_fogModeVal = s_fogDistModeVal = -1;
    s_fogColorCache[0]=s_fogColorCache[1]=s_fogColorCache[2]=s_fogColorCache[3]=-1.0f;
}


void renderFogf(RenderFogParameter parameter, float value)
{
    GLenum glParameter = GL_FOG_DENSITY;
    switch (parameter)
    {
        case RenderFogParameter::Density:
            if (s_fogDensity == value) return;
            s_fogDensity = value; glParameter = GL_FOG_DENSITY; break;
        case RenderFogParameter::Start:
            if (s_fogStart == value) return;
            s_fogStart = value; glParameter = GL_FOG_START; break;
        case RenderFogParameter::End:
            if (s_fogEnd == value) return;
            s_fogEnd = value; glParameter = GL_FOG_END; break;
        case RenderFogParameter::Mode: glParameter = GL_FOG_MODE; break;
        case RenderFogParameter::Color: glParameter = GL_FOG_COLOR; break;
        case RenderFogParameter::DistanceMode:
#ifdef GL_FOG_DISTANCE_MODE_NV
            glParameter = GL_FOG_DISTANCE_MODE_NV;
#else
            return;
#endif
            break;
    }
    glFogf(glParameter, value);
}

void renderFogi(RenderFogParameter parameter, RenderFogMode value)
{
    const bool dist = parameter == RenderFogParameter::DistanceMode;
    const GLenum glParameter = dist ? GL_FOG_DISTANCE_MODE_NV : GL_FOG_MODE;
    GLint glMode = GL_LINEAR;
    switch (value)
    {
        case RenderFogMode::Exp: glMode = GL_EXP; break;
        case RenderFogMode::Exp2: glMode = GL_EXP2; break;
        case RenderFogMode::Linear: glMode = GL_LINEAR; break;
        case RenderFogMode::EyeRadial: glMode = GL_EYE_RADIAL_NV; break;
    }
    if (dist) { if (s_fogDistModeVal == glMode) return; s_fogDistModeVal = glMode; }
    else { if (s_fogModeVal == glMode) return; s_fogModeVal = glMode; }
    glFogi(glParameter, glMode);
}

void renderFogColor(const float* values)
{
    if (values && s_fogColorCache[0]==values[0] && s_fogColorCache[1]==values[1] && s_fogColorCache[2]==values[2] && s_fogColorCache[3]==values[3]) return;
    if (values) { s_fogColorCache[0]=values[0]; s_fogColorCache[1]=values[1]; s_fogColorCache[2]=values[2]; s_fogColorCache[3]=values[3]; }
    glFogfv(GL_FOG_COLOR, values);
}

void renderLightfv(int lightIndex, RenderLightParameter parameter, const float* values)
{
    GLenum glParameter = GL_POSITION;
    switch (parameter)
    {
        case RenderLightParameter::Ambient: glParameter = GL_AMBIENT; break;
        case RenderLightParameter::Diffuse: glParameter = GL_DIFFUSE; break;
        case RenderLightParameter::Specular: glParameter = GL_SPECULAR; break;
        case RenderLightParameter::Position: glParameter = GL_POSITION; break;
    }
    glLightfv(GL_LIGHT0 + lightIndex, glParameter, values);
}

void renderLightModelAmbient(const float* values)
{
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, values);
}

void renderColorMaterial(RenderFace face, RenderColorMaterialMode mode)
{
#if !PLATFORM_PSP
    GLenum glFace = face == RenderFace::Front ? GL_FRONT : face == RenderFace::Back ? GL_BACK : GL_FRONT_AND_BACK;
    GLenum glMode = mode == RenderColorMaterialMode::Ambient ? GL_AMBIENT : GL_AMBIENT_AND_DIFFUSE;
    glColorMaterial(glFace, glMode);
#else
    // PSPGL lacks glColorMaterial; emulate by setting a white material so
    // lit entities/models are not darkened by default material.
    (void)mode;
    GLenum glFace = face == RenderFace::Front ? GL_FRONT : face == RenderFace::Back ? GL_BACK : GL_FRONT_AND_BACK;
    const GLfloat white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    glMaterialfv(glFace, GL_AMBIENT, white);
    glMaterialfv(glFace, GL_DIFFUSE, white);
#endif
}

void renderShadeModel(RenderShadeModel model)
{
    glShadeModel(model == RenderShadeModel::Smooth ? GL_SMOOTH : GL_FLAT);
}

void renderClear(unsigned int mask)
{
    glClear(static_cast<GLbitfield>(mask));
}

void renderFinishGpu()
{
    glFinish();
}

// The GL backend has no separate submit step: SDL_GL_SwapWindow is the frame
// boundary and the driver already pipelines behind it.
void renderSubmitFrame()
{
}

void renderClearColor(float r, float g, float b, float a)
{
    glClearColor(r, g, b, a);
}

void renderClearDepth(double depth)
{
    glClearDepth(depth);
}

void renderPolygonOffset(float factor, float units)
{
    glPolygonOffset(factor, units);
}

void renderLineWidth(float width)
{
    glLineWidth(width);
}

void renderViewport(int x, int y, int width, int height)
{
    glViewport(x, y, width, height);
}

void renderGetViewport(int* values)
{
    if (values != nullptr)
        glGetIntegerv(GL_VIEWPORT, values);
}

void renderGetMatrix(RenderMatrixQuery query, float* values)
{
    GLenum glQuery = query == RenderMatrixQuery::Projection ? GL_PROJECTION_MATRIX : query == RenderMatrixQuery::Texture ? GL_TEXTURE_MATRIX : GL_MODELVIEW_MATRIX;
    glGetFloatv(glQuery, values);
}

const unsigned char* renderGetString(RenderStringQuery query)
{
    GLenum glQuery = query == RenderStringQuery::Vendor ? GL_VENDOR : query == RenderStringQuery::Renderer ? GL_RENDERER : query == RenderStringQuery::Version ? GL_VERSION : GL_EXTENSIONS;
    return glGetString(glQuery);
}

bool renderSupportsFeature(RenderFeature feature)
{
    switch (feature)
    {
        case RenderFeature::FancyFogDistance:
            return glExtensionSupportedShim("GL_NV_fog_distance");
        case RenderFeature::OcclusionQuery:
            return glExtensionSupportedShim("GL_ARB_occlusion_query");
        case RenderFeature::Mipmaps:
            return desktopHasOpenGL12();
        case RenderFeature::AnisotropicFiltering:
            return glExtensionSupportedShim("GL_EXT_texture_filter_anisotropic");
        case RenderFeature::MultisampleAntialiasing:
            return renderGetMaxSamples() > 0;
    }
    return false;
}

unsigned int renderGetError()
{
    return glGetError();
}

void renderFogHint(RenderHintMode mode)
{
#ifndef PLATFORM_PSP
    glHint(GL_FOG_HINT, mode == RenderHintMode::Nicest ? GL_NICEST : GL_FASTEST);
#else
    (void)mode;
#endif
}


void renderMatrixMode(RenderMatrixMode mode)
{
    switch (mode)
    {
        case RenderMatrixMode::ModelView: glMatrixMode(GL_MODELVIEW); break;
        case RenderMatrixMode::Projection: glMatrixMode(GL_PROJECTION); break;
        case RenderMatrixMode::Texture: glMatrixMode(GL_TEXTURE); break;
    }
}

void renderLoadIdentity()
{
    glLoadIdentity();
}

void renderPushMatrix()
{
#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0)
    {
        PspDisplayCmd cmd;
        cmd.type = PspDisplayCmdType::PushMatrix;
        s_pspLists[s_pspCurrentRecordingList].commands.push_back(cmd);
        return;
    }
#endif
    glPushMatrix();
}

void renderPopMatrix()
{
#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0)
    {
        PspDisplayCmd cmd;
        cmd.type = PspDisplayCmdType::PopMatrix;
        s_pspLists[s_pspCurrentRecordingList].commands.push_back(cmd);
        return;
    }
#endif
    glPopMatrix();
}

void renderTranslate(float x, float y, float z)
{
#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0)
    {
        PspDisplayCmd cmd;
        cmd.type = PspDisplayCmdType::Translate;
        cmd.data.translate.x = x;
        cmd.data.translate.y = y;
        cmd.data.translate.z = z;
        s_pspLists[s_pspCurrentRecordingList].commands.push_back(cmd);
        return;
    }
#endif
    glTranslatef(x, y, z);
}

void renderRotate(float angle, float x, float y, float z)
{
#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0)
    {
        PspDisplayCmd cmd;
        cmd.type = PspDisplayCmdType::Rotate;
        cmd.data.rotate.angle = angle;
        cmd.data.rotate.x = x;
        cmd.data.rotate.y = y;
        cmd.data.rotate.z = z;
        s_pspLists[s_pspCurrentRecordingList].commands.push_back(cmd);
        return;
    }
#endif
    glRotatef(angle, x, y, z);
}

void renderScale(float x, float y, float z)
{
#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0)
    {
        PspDisplayCmd cmd;
        cmd.type = PspDisplayCmdType::Scale;
        cmd.data.scale.x = x;
        cmd.data.scale.y = y;
        cmd.data.scale.z = z;
        s_pspLists[s_pspCurrentRecordingList].commands.push_back(cmd);
        return;
    }
#endif
    glScalef(x, y, z);
}

void renderScaleDouble(double x, double y, double z)
{
    glScaled(x, y, z);
}

void renderFrustum(double left, double right, double bottom, double top, double nearValue, double farValue)
{
    glFrustum(left, right, bottom, top, nearValue, farValue);
}

void renderOrtho(double left, double right, double bottom, double top, double nearValue, double farValue)
{
    glOrtho(left, right, bottom, top, nearValue, farValue);
}

void renderGenerateOcclusionQueries(int count, int* queries)
{
    glGenQueriesARB(static_cast<GLsizei>(count), reinterpret_cast<GLuint*>(queries));
}

void renderBeginOcclusionQuery(int query)
{
    glBeginQueryARB(GL_SAMPLES_PASSED_ARB, static_cast<GLuint>(query));
}

void renderEndOcclusionQuery()
{
    glEndQueryARB(GL_SAMPLES_PASSED_ARB);
}

bool renderOcclusionQueryResultAvailable(int query)
{
    GLuint value = 0;
    glGetQueryObjectuivARB(static_cast<GLuint>(query), GL_QUERY_RESULT_AVAILABLE_ARB, &value);
    return value != 0;
}

unsigned int renderOcclusionQueryResult(int query)
{
    GLuint value = 0;
    glGetQueryObjectuivARB(static_cast<GLuint>(query), GL_QUERY_RESULT_ARB, &value);
    return static_cast<unsigned int>(value);
}

bool renderReadPixelsRgb(int x, int y, int width, int height, void* pixels)
{
    if (pixels == nullptr || width <= 0 || height <= 0) return false;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(x, y, width, height, GL_RGB, GL_UNSIGNED_BYTE, pixels);
    return true;
}

void renderSetLegacyPresentationGamma(bool)
{
    // Desktop uses the real GLSL framebuffer gamma pass.
}

bool renderCopyFramebufferToBoundTexture(int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0) return false;
#ifndef PLATFORM_PSP
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x, y, width, height);
    return glGetError() == GL_NO_ERROR;
#else
    (void)x; (void)y;
    return true;
#endif
}



bool renderCaptureInterleaved(const RenderInterleavedMesh& mesh, RenderCapturedMesh& out, bool append)
{
    if (mesh.data == nullptr || mesh.stride <= 0 || mesh.count <= 0)
        return false;
    if (!append)
        out.clear();
#if PLATFORM_PSP
    const bool compact24 = (!mesh.hasNormals && !mesh.positionShort && mesh.stride == 32 &&
                            (!mesh.hasTexture || mesh.texCoordOffset == 12) &&
                            (!mesh.hasColor || mesh.colorOffset == 20));
    const int targetStride = compact24 ? 24 : mesh.stride;
    const bool targetHasBrightness = compact24 ? false : mesh.hasBrightness;
    const int targetBrightnessOffset = compact24 ? 0 : mesh.brightnessOffset;
#else
    const int targetStride = mesh.stride;
    const bool targetHasBrightness = mesh.hasBrightness;
    const int targetBrightnessOffset = mesh.brightnessOffset;
#endif
    if (!out.empty() && (out.stride != targetStride || out.primitive != mesh.primitive ||
        out.positionShort != mesh.positionShort ||
        out.hasTexture != mesh.hasTexture || (mesh.hasTexture && out.texCoordOffset != mesh.texCoordOffset) ||
        out.hasColor != mesh.hasColor || (mesh.hasColor && out.colorOffset != mesh.colorOffset) ||
        out.hasNormals != mesh.hasNormals || (mesh.hasNormals && out.normalOffset != mesh.normalOffset) ||
        out.hasBrightness != targetHasBrightness || (targetHasBrightness && out.brightnessOffset != targetBrightnessOffset)))
        return false;
    if (out.empty()) {
        out.stride = targetStride; out.primitive = mesh.primitive; out.positionShort = mesh.positionShort;
        out.hasTexture = mesh.hasTexture; out.texCoordOffset = mesh.texCoordOffset;
        out.hasColor = mesh.hasColor; out.colorOffset = mesh.colorOffset;
        out.hasNormals = mesh.hasNormals; out.normalOffset = mesh.normalOffset;
        out.hasBrightness = targetHasBrightness; out.brightnessOffset = targetBrightnessOffset;
    }
#if PLATFORM_PSP
    if (compact24)
    {
        const std::int32_t* src = reinterpret_cast<const std::int32_t*>(
            static_cast<const unsigned char*>(mesh.data) + (size_t)mesh.first * mesh.stride);
        const size_t old = out.raw.size();
        out.raw.resize(old + (size_t)mesh.count * 6u);
        std::int32_t* dst = out.raw.data() + old;
        for (int i = 0; i < mesh.count; ++i)
        {
            dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2];
            dst[3] = src[3]; dst[4] = src[4]; dst[5] = src[5];
            src += 8;
            dst += 6;
        }
        out.vertexCount += mesh.count;
        return true;
    }
#endif
    const unsigned char* src = static_cast<const unsigned char*>(mesh.data) + (size_t)mesh.first * mesh.stride;
    const size_t bytes = (size_t)mesh.count * mesh.stride;
    const size_t old = out.raw.size();
    out.raw.resize(old + (bytes + 3u) / 4u);
    std::memcpy(reinterpret_cast<unsigned char*>(out.raw.data()) + old * 4u, src, bytes);
    out.vertexCount += mesh.count;
    return true;
}

#if PLATFORM_PSP
static GLuint s_pspBoundVbo = 0;
#endif

bool renderDrawInterleaved(const RenderInterleavedMesh& mesh)
{
#if PLATFORM_PSP
    if ((mesh.data == nullptr && s_pspBoundVbo == 0) || mesh.stride <= 0 || mesh.count <= 0)
#else
    if (mesh.data == nullptr || mesh.stride <= 0 || mesh.count <= 0)
#endif
        return false;

#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0)
    {
        if (static_cast<std::size_t>(s_pspCurrentRecordingList) >= s_pspLists.size())
            s_pspLists.resize(s_pspCurrentRecordingList + 1);

        RenderCapturedMesh captured;
        if (!renderCaptureInterleaved(mesh, captured, false))
            return false;

        std::uint32_t meshIdx = static_cast<std::uint32_t>(s_pspLists[s_pspCurrentRecordingList].meshes.size());
        s_pspLists[s_pspCurrentRecordingList].meshes.push_back(std::move(captured));

        PspDisplayCmd cmd;
        cmd.type = PspDisplayCmdType::DrawCaptured;
        cmd.data.meshIndex = meshIdx;
        s_pspLists[s_pspCurrentRecordingList].commands.push_back(cmd);
        return true;
    }
#endif

    auto pointerForOffset = [&](int offset) -> const void*
    {
        return reinterpret_cast<const unsigned char*>(mesh.data) + offset;
    };

#if !PLATFORM_PSP
    clientActiveTextureCompat(GL_TEXTURE0_ARB);
#endif
#if PLATFORM_PSP
    // PSP fast path: all client-state toggles go through the cache. Consecutive
    // terrain meshes share the same layout, so after the first draw almost all
    // of these become no-ops (the big win: no per-draw disable/re-enable pair).
    if (mesh.hasTexture)
    {
        pspSetTex2D(true);
        // No UV matrix scaling: it's too expensive in PSPGL and can break state.
        if (s_pspUvScaled) { glMatrixMode(GL_TEXTURE); glLoadIdentity(); glMatrixMode(GL_MODELVIEW); s_pspUvScaled = false; }
        glTexCoordPointer(2, GL_FLOAT, mesh.stride, pointerForOffset(mesh.texCoordOffset));
        pspSetClientState(GL_TEXTURE_COORD_ARRAY, s_clTexCoord, true);
    }
    else
    {
        pspSetTex2D(false);
        pspSetClientState(GL_TEXTURE_COORD_ARRAY, s_clTexCoord, false);
    }

    if (mesh.hasColor)
    {
        glColorPointer(4, GL_UNSIGNED_BYTE, mesh.stride, pointerForOffset(mesh.colorOffset));
        pspSetClientState(GL_COLOR_ARRAY, s_clColor, true);
    }
    else
    {
        pspSetClientState(GL_COLOR_ARRAY, s_clColor, false);
        if (s_pspColorDirty)
        {
            glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
            s_pspColorDirty = false;
        }
    }
#else
    if (mesh.hasTexture)
    {
        glTexCoordPointer(2, GL_FLOAT, mesh.stride, pointerForOffset(mesh.texCoordOffset));
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    }
    else
    {
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    }
    if (mesh.hasBrightness)
    {
        clientActiveTextureCompat(GL_TEXTURE1_ARB);
        glTexCoordPointer(2, GL_SHORT, mesh.stride, pointerForOffset(mesh.brightnessOffset));
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        clientActiveTextureCompat(GL_TEXTURE0_ARB);
    }
    if (mesh.hasColor)
    {
        glColorPointer(4, GL_UNSIGNED_BYTE, mesh.stride, pointerForOffset(mesh.colorOffset));
        glEnableClientState(GL_COLOR_ARRAY);
    }
    else
    {
        glDisableClientState(GL_COLOR_ARRAY);
    }
#endif
#if PLATFORM_PSP
    if (mesh.hasNormals)
    {
        glNormalPointer(GL_BYTE, mesh.stride, pointerForOffset(mesh.normalOffset));
        pspSetClientState(GL_NORMAL_ARRAY, s_clNormal, true);
    }
    else
    {
        pspSetClientState(GL_NORMAL_ARRAY, s_clNormal, false);
    }

    glVertexPointer(3, mesh.positionShort ? GL_SHORT : GL_FLOAT, mesh.stride, pointerForOffset(mesh.positionOffset));
    pspSetClientState(GL_VERTEX_ARRAY, s_clVertex, true);

    glDrawArrays(static_cast<GLenum>(renderPrimitiveValue(mesh.primitive)), mesh.first, mesh.count);
    ++s_pspDrawCount;
    s_pspVertexCount += static_cast<unsigned int>(mesh.count);
#else
    if (mesh.hasNormals)
    {
        glNormalPointer(GL_BYTE, mesh.stride, pointerForOffset(mesh.normalOffset));
        glEnableClientState(GL_NORMAL_ARRAY);
    }
    else
    {
        glDisableClientState(GL_NORMAL_ARRAY);
    }

    glVertexPointer(3, mesh.positionShort ? GL_SHORT : GL_FLOAT, mesh.stride, pointerForOffset(mesh.positionOffset));
    glEnableClientState(GL_VERTEX_ARRAY);
    glDrawArrays(static_cast<GLenum>(renderPrimitiveValue(mesh.primitive)), mesh.first, mesh.count);
    glDisableClientState(GL_VERTEX_ARRAY);
#endif

#if PLATFORM_PSP
    // NOTE: client states are deliberately left enabled (cached). The next
    // interleaved draw reuses them; the only other writers of client state in
    // this backend are the invalidation hooks in renderEnable/renderDisable.
    if (mesh.hasTexture)
    {
        // leave texture matrix as identity-or-scaled; next draw sets it. Avoid pop cost.
    }
    if (mesh.hasColor)
    {
        // Defer white restore until an uncolored draw actually needs it,
        // avoiding ~40 redundant glColor4f calls across consecutive terrain draws.
        s_pspColorDirty = true;
    }
#else
    if (mesh.hasTexture)
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    if (mesh.hasBrightness)
    {
        clientActiveTextureCompat(GL_TEXTURE1_ARB);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        clientActiveTextureCompat(GL_TEXTURE0_ARB);
    }
    if (mesh.hasColor)
    {
        glDisableClientState(GL_COLOR_ARRAY);
        glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    }
#endif
#if !PLATFORM_PSP
    if (mesh.hasNormals)
        glDisableClientState(GL_NORMAL_ARRAY);
#endif

    return true;
}

#if PLATFORM_PSP
void renderReleaseCapturedVbo(RenderCapturedMesh& mesh)
{
    if (mesh.pspVbo != 0)
    {
        GLuint id = static_cast<GLuint>(mesh.pspVbo);
        glDeleteBuffers(1, &id);
        mesh.pspVbo = 0;
    }
}

void renderUploadCapturedVbo(RenderCapturedMesh& mesh)
{
    if (mesh.vertexCount <= 0 || mesh.raw.empty())
    {
        renderReleaseCapturedVbo(mesh);
        return;
    }
    GLuint id = static_cast<GLuint>(mesh.pspVbo);
    if (id == 0)
        glGenBuffers(1, &id);
    if (id != 0)
    {
        glBindBuffer(GL_ARRAY_BUFFER, id);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(mesh.raw.size() * sizeof(std::int32_t)),
                     mesh.raw.data(),
                     GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        mesh.pspVbo = static_cast<unsigned int>(id);
        std::vector<std::int32_t>().swap(mesh.raw);
    }
}
#endif

bool renderDrawCapturedRanges(const RenderCapturedMesh& mesh, const int* firsts, const int* counts, int rangeCount)
{
#if PLATFORM_PSP
    if (mesh.empty() || firsts == nullptr || counts == nullptr || rangeCount <= 0)
        return false;

    const unsigned char* basePtr = nullptr;
    if (mesh.pspVbo != 0)
    {
        s_pspBoundVbo = static_cast<GLuint>(mesh.pspVbo);
        glBindBuffer(GL_ARRAY_BUFFER, s_pspBoundVbo);
    }
    else
    {
        basePtr = reinterpret_cast<const unsigned char*>(mesh.raw.data());
    }

    auto ptrAt = [&](int offset) -> const void*
    {
        return basePtr + offset;
    };

    if (mesh.hasTexture)
    {
        pspSetTex2D(true);
        if (s_pspUvScaled) { glMatrixMode(GL_TEXTURE); glLoadIdentity(); glMatrixMode(GL_MODELVIEW); s_pspUvScaled = false; }
        glTexCoordPointer(2, GL_FLOAT, mesh.stride, ptrAt(mesh.texCoordOffset));
        pspSetClientState(GL_TEXTURE_COORD_ARRAY, s_clTexCoord, true);
    }
    else
    {
        pspSetTex2D(false);
        pspSetClientState(GL_TEXTURE_COORD_ARRAY, s_clTexCoord, false);
    }

    if (mesh.hasColor)
    {
        glColorPointer(4, GL_UNSIGNED_BYTE, mesh.stride, ptrAt(mesh.colorOffset));
        pspSetClientState(GL_COLOR_ARRAY, s_clColor, true);
    }
    else
    {
        pspSetClientState(GL_COLOR_ARRAY, s_clColor, false);
        if (s_pspColorDirty)
        {
            glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
            s_pspColorDirty = false;
        }
    }

    if (mesh.hasNormals)
    {
        glNormalPointer(GL_BYTE, mesh.stride, ptrAt(mesh.normalOffset));
        pspSetClientState(GL_NORMAL_ARRAY, s_clNormal, true);
    }
    else
    {
        pspSetClientState(GL_NORMAL_ARRAY, s_clNormal, false);
    }

    glVertexPointer(3, mesh.positionShort ? GL_SHORT : GL_FLOAT, mesh.stride, ptrAt(mesh.positionOffset));
    pspSetClientState(GL_VERTEX_ARRAY, s_clVertex, true);

    const GLenum prim = static_cast<GLenum>(renderPrimitiveValue(mesh.primitive));
    for (int i = 0; i < rangeCount; ++i)
    {
        if (counts[i] <= 0)
            continue;
        glDrawArrays(prim, firsts[i], counts[i]);
        ++s_pspDrawCount;
        s_pspVertexCount += static_cast<unsigned int>(counts[i]);
    }

    if (mesh.hasColor)
        s_pspColorDirty = true;

    if (mesh.pspVbo != 0)
    {
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        s_pspBoundVbo = 0;
    }
    return true;
#else
    (void)mesh; (void)firsts; (void)counts; (void)rangeCount;
    return false;
#endif
}

bool renderDrawCaptured(const RenderCapturedMesh& mesh)
{
    if (mesh.empty()) return false;
    RenderInterleavedMesh view;
    view.stride = mesh.stride; view.count = mesh.vertexCount;
    view.primitive = mesh.primitive; view.positionShort = mesh.positionShort; view.positionOffset = mesh.positionOffset;
    view.hasTexture = mesh.hasTexture; view.texCoordOffset = mesh.texCoordOffset;
    view.hasColor = mesh.hasColor; view.colorOffset = mesh.colorOffset;
    view.hasNormals = mesh.hasNormals; view.normalOffset = mesh.normalOffset;
    view.hasBrightness = mesh.hasBrightness; view.brightnessOffset = mesh.brightnessOffset;
#if PLATFORM_PSP
    if (mesh.pspVbo != 0)
    {
        view.data = nullptr;
        s_pspBoundVbo = static_cast<GLuint>(mesh.pspVbo);
        glBindBuffer(GL_ARRAY_BUFFER, s_pspBoundVbo);
        const bool ok = renderDrawInterleaved(view);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        s_pspBoundVbo = 0;
        return ok;
    }
#endif
    view.data = mesh.raw.data();
    return renderDrawInterleaved(view);
}

int renderGenerateDisplayLists(int count)
{
#if PLATFORM_PSP
    if (count <= 0) return 0;
    if (s_pspLists.empty())
    {
        s_pspLists.resize(1); // 0 is invalid / null
    }
    // Try to find a contiguous block of 'count' inactive slots in s_pspLists
    int run = 0;
    int runStart = 0;
    for (std::size_t i = 1; i < s_pspLists.size(); ++i)
    {
        if (!s_pspLists[i].inUse)
        {
            if (run == 0) runStart = static_cast<int>(i);
            run++;
            if (run == count)
            {
                for (int j = 0; j < count; ++j)
                {
                    s_pspLists[runStart + j].clear();
                    s_pspLists[runStart + j].inUse = true;
                }
                return runStart;
            }
        }
        else
        {
            run = 0;
        }
    }
    int base = static_cast<int>(s_pspLists.size());
    s_pspLists.resize(base + count);
    for (int j = 0; j < count; ++j)
    {
        s_pspLists[base + j].clear();
        s_pspLists[base + j].inUse = true;
    }
    return base;
#else
    return static_cast<int>(glGenLists(static_cast<GLsizei>(count)));
#endif
}

void renderDeleteDisplayLists(int first, int count)
{
#if PLATFORM_PSP
    if (first <= 0 || count <= 0) return;
    int end = first + count;
    if (static_cast<std::size_t>(end) > s_pspLists.size())
        end = static_cast<int>(s_pspLists.size());
    for (int i = first; i < end; ++i)
    {
        s_pspLists[i].clear();
    }
#else
    glDeleteLists(static_cast<GLuint>(first), static_cast<GLsizei>(count));
#endif
}

void renderBeginDisplayList(int list)
{
#if PLATFORM_PSP
    if (list <= 0) return;
    if (static_cast<std::size_t>(list) >= s_pspLists.size())
    {
        s_pspLists.resize(list + 1);
    }
    s_pspLists[list].clear();
    s_pspLists[list].inUse = true;
    s_pspCurrentRecordingList = list;
#else
    glNewList(static_cast<GLuint>(list), GL_COMPILE);
#endif
}

void renderEndDisplayList()
{
#if PLATFORM_PSP
    if (s_pspCurrentRecordingList > 0 &&
        static_cast<std::size_t>(s_pspCurrentRecordingList) < s_pspLists.size())
    {
        PspDisplayList& dl = s_pspLists[s_pspCurrentRecordingList];
        for (auto& m : dl.meshes)
            renderUploadCapturedVbo(m);
    }
    s_pspCurrentRecordingList = 0;
#else
    glEndList();
#endif
}

int renderGetDisplayListTexture(int list)
{
#if PLATFORM_PSP
    if (list <= 0 || static_cast<std::size_t>(list) >= s_pspLists.size())
        return 0;
    PspDisplayList& dl = s_pspLists[list];
    if (!dl.texCacheValid)
    {
        dl.texCache = 0;
        for (const PspDisplayCmd& cmd : dl.commands)
        {
            if (cmd.type == PspDisplayCmdType::BindTexture)
            {
                dl.texCache = cmd.data.integer;
                break;
            }
        }
        dl.texCacheValid = true;
    }
    return dl.texCache;
#else
    return 0;
#endif
}

void renderCallDisplayList(int list)
{
#if PLATFORM_PSP
    if (list <= 0 || static_cast<std::size_t>(list) >= s_pspLists.size())
        return;

    if (s_pspCurrentRecordingList > 0)
    {
        PspDisplayCmd cmd;
        cmd.type = PspDisplayCmdType::CallList;
        cmd.data.integer = list;
        s_pspLists[s_pspCurrentRecordingList].commands.push_back(cmd);
        return;
    }

    const PspDisplayList& dl = s_pspLists[list];
    if (!dl.inUse)
        return;

    for (const PspDisplayCmd& cmd : dl.commands)
    {
        switch (cmd.type)
        {
            case PspDisplayCmdType::DrawCaptured:
                if (cmd.data.meshIndex < dl.meshes.size())
                    renderDrawCaptured(dl.meshes[cmd.data.meshIndex]);
                break;
            case PspDisplayCmdType::PushMatrix:
                glPushMatrix();
                break;
            case PspDisplayCmdType::PopMatrix:
                glPopMatrix();
                break;
            case PspDisplayCmdType::Translate:
                glTranslatef(cmd.data.translate.x, cmd.data.translate.y, cmd.data.translate.z);
                break;
            case PspDisplayCmdType::Scale:
                glScalef(cmd.data.scale.x, cmd.data.scale.y, cmd.data.scale.z);
                break;
            case PspDisplayCmdType::Rotate:
                glRotatef(cmd.data.rotate.angle, cmd.data.rotate.x, cmd.data.rotate.y, cmd.data.rotate.z);
                break;
            case PspDisplayCmdType::Color4f:
                glColor4f(cmd.data.color.r, cmd.data.color.g, cmd.data.color.b, cmd.data.color.a);
                break;
            case PspDisplayCmdType::BindTexture:
                if (s_pspBoundTexture != static_cast<GLuint>(cmd.data.integer))
                {
                    s_pspBoundTexture = static_cast<GLuint>(cmd.data.integer);
                    ++s_pspBindCount;
                    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(cmd.data.integer));
                    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
                }
                break;
            case PspDisplayCmdType::CallList:
                renderCallDisplayList(cmd.data.integer);
                break;
        }
    }
#else
    glCallList(static_cast<GLuint>(list));
#endif
}

void renderCallDisplayLists(int count, const int* lists)
{
#if PLATFORM_PSP
    if (lists == nullptr || count <= 0) return;
    for (int i = 0; i < count; ++i)
    {
        renderCallDisplayList(lists[i]);
    }
#else
    glCallLists(static_cast<GLsizei>(count), GL_INT, lists);
#endif
}

