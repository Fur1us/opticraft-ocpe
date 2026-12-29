#include "platform/ClientProfilerBackend.h"

#ifdef PSP_PLATFORM

#include "platform/Log.h"
#include "platform/Profiler.h"
#include <psptypes.h>
#include <psprtc.h>
#include <psppower.h>
#include <algorithm>
#include <cstdio>

void pspPerfFlushPhases();

// Render backend hooks (RenderAPI_GL.cpp): per-frame draw statistics.
void pspRenderGetStats(unsigned int& draws, unsigned int& verts, unsigned int& binds);
void pspRenderResetStats();

namespace ClientProfilerBackend
{
namespace
{
    u64 s_frameStartUs = 0;
    u64 s_prevFrameUs = 0;
    u64 s_accFrameUs = 0;
    u64 s_accTickUs = 0;
    u64 s_accRenderUs = 0;
    u64 s_accSwapUs = 0;
    u64 s_maxFrameUs = 0;
    int s_frames = 0;
    int s_accChunkUpdates = 0;
    int s_accTicks = 0;
    unsigned int s_accDraws = 0;
    unsigned int s_accVerts = 0;
    unsigned int s_accBinds = 0;

    u64 nowUs()
    {
        u64 t = 0;
        sceRtcGetCurrentTick(&t);
        // sceRtcGetCurrentTick returns ticks; frequency is 1,000,000 on PSP.
        return t;
    }
}

void frameBegin()
{
    const u64 now = nowUs();
    // Duration of the PREVIOUS frame, needed by RenderGlobal's adaptive mesh
    // deferral (a PSP section rebuild is uninterruptible ~30-40ms, so meshing
    // is skipped on the frame that follows a slow one).
    if (s_frameStartUs != 0 && now > s_frameStartUs)
        s_prevFrameUs = now - s_frameStartUs;
    s_frameStartUs = now;
}

// Times a buffer swap (lwjgl::Display::swapBuffers) that would otherwise fall
// outside every phase measurement. Called from Minecraft.cpp on PSP.
void swapTimed(void (*fn)())
{
    const u64 t0 = nowUs();
    fn();
    const u64 t1 = nowUs();
    if (t1 > t0) s_accSwapUs += (t1 - t0);
}

void ticks(long long ns, int ticksThisFrame)
{
#if MC_LOG_LEVEL > 0
    s_accTickUs += static_cast<u64>(ns / 1000LL);
    s_accTicks += ticksThisFrame;
#else
    (void)ns;
    (void)ticksThisFrame;
#endif
}

static u64 s_accDisplayUs = 0;
void lighting(long long) {}
void displayUpdate(long long ns)
{
#if MC_LOG_LEVEL > 0
    s_accDisplayUs += static_cast<u64>(ns / 1000LL);
#else
    (void)ns;
#endif
}

void render(long long ns)
{
#if MC_LOG_LEVEL > 0
    s_accRenderUs += static_cast<u64>(ns / 1000LL);
    // Feed Profiler_PSP's "other" (render window minus measured phases).
    platformProfileRenderWindowUs(ns / 1000LL);
#else
    (void)ns;
#endif
}

void frameEnd(long long frameNs, long long, long long, int, int chunkUpdates, World*, RenderGlobal*)
{
#if MC_LOG_LEVEL <= 0
    (void)frameNs;
    (void)chunkUpdates;
    return;
#else
    const u64 frameUs = static_cast<u64>(frameNs / 1000LL);
    s_accFrameUs += frameUs;
    if (frameUs > s_maxFrameUs) s_maxFrameUs = frameUs;
    s_accChunkUpdates += chunkUpdates;
    ++s_frames;

    unsigned int draws = 0, verts = 0, binds = 0;
    pspRenderGetStats(draws, verts, binds);
    s_accDraws += draws;
    s_accVerts += verts;
    s_accBinds += binds;
    pspRenderResetStats();

    if (s_frames >= 60)
    {
        const float inv = 1.0f / static_cast<float>(s_frames);
        const float avgFrameMs = static_cast<float>(s_accFrameUs) * inv / 1000.0f;
        const float avgTickMs = static_cast<float>(s_accTickUs) * inv / 1000.0f;
        const float avgRenderMs = static_cast<float>(s_accRenderUs) * inv / 1000.0f;
        const float avgSwapMs = static_cast<float>(s_accSwapUs) * inv / 1000.0f;
        const float maxFrameMs = static_cast<float>(s_maxFrameUs) / 1000.0f;
        const float fps = avgFrameMs > 0.0f ? 1000.0f / avgFrameMs : 0.0f;
        char buf[384];
        std::snprintf(buf, sizeof(buf),
                    "[PSP PERF] fps=%.1f avg=%.2fms max=%.2fms render=%.2fms tick=%.2fms chunks=%d ticks=%d cpu=%dMHz bus=%dMHz",
                    fps, avgFrameMs, maxFrameMs, avgRenderMs, avgTickMs,
                    s_accChunkUpdates / s_frames, s_accTicks,
                    scePowerGetCpuClockFrequencyInt(), scePowerGetBusClockFrequencyInt());
        MC_LOG_INFO("perf", "%s\n", buf);
#if MC_LOG_LEVEL > 0
        std::FILE* f = std::fopen("./psp_perf.txt", "a");
        if (f) { std::fputs(buf, f); std::fputc('\n', f); std::fclose(f); }
#endif
        char buf2[384];
        std::snprintf(buf2, sizeof(buf2),
                    "[PSP DRAW] draws=%.0f verts=%.0f binds=%.0f swap=%.2fms disp=%.2fms",
                    static_cast<float>(s_accDraws) * inv,
                    static_cast<float>(s_accVerts) * inv,
                    static_cast<float>(s_accBinds) * inv,
                    avgSwapMs,
                    static_cast<float>(s_accDisplayUs) * inv / 1000.0f);
        MC_LOG_INFO("perf", "%s\n", buf2);
#if MC_LOG_LEVEL > 0
        f = std::fopen("./psp_perf.txt", "a");
        if (f) { std::fputs(buf2, f); std::fputc('\n', f); std::fclose(f); }
#endif
        ::pspPerfFlushPhases();
        s_accFrameUs = s_accTickUs = s_accRenderUs = s_accSwapUs = s_accDisplayUs = s_maxFrameUs = 0;
        s_accChunkUpdates = s_accTicks = 0;
        s_accDraws = s_accVerts = s_accBinds = 0;
        s_frames = 0;
    }
#endif
}
}

// Global scope (external linkage; extern-declared in RenderGlobal.cpp).
long long pspLastFrameUs()
{
    return static_cast<long long>(ClientProfilerBackend::s_prevFrameUs);
}

#endif // PSP_PLATFORM
