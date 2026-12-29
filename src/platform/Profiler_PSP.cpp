#include "platform/Profiler.h"

#ifdef PSP_PLATFORM

#include "platform/Log.h"
#include <psptypes.h>
#include <psprtc.h>
#include <cstdio>
#include <cstring>

static u64 s_phaseUs[20] = {};
static u64 s_meshUs = 0;
static int s_meshCount = 0;
// Total render window fed by ClientProfilerBackend::render() so the flush can
// report the cost that no phase timer covered ("other").
static u64 s_renderWinUs = 0;
static u64 s_diagUs[8] = {};
static const char* const k_diagNames[] = {"setup","cldFog","cldRender","cldFog2","handClear","rwOther","fog","d7"};
// Tick spans reported by Minecraft.cpp via platformProfileTickPhase. Names
// must match the ClientProfiler::tickPhase("...") call sites; "other" catches
// any name that falls out of sync with this table.
static const char* const k_tickPhaseNames[] = {
    "stats", "mouseOver", "chunkCacheCfg", "controller", "dynTex", "input",
    "joinChunks", "erTick", "entities", "worldTick", "randomDisplay", "effects",
    "other"
};
static const int PSP_TICK_PHASE_COUNT =
    static_cast<int>(sizeof(k_tickPhaseNames) / sizeof(k_tickPhaseNames[0]));
static u64 s_tickPhaseUs[13] = {};
static char s_tickLine[256] = "";
static u64 nowUs()
{
    u64 t = 0;
    sceRtcGetCurrentTick(&t);
    static const u32 tickRes = sceRtcGetTickResolution();
    if (tickRes == 0) return t;
    return (t * 1000000ULL) / static_cast<u64>(tickRes);
}
static void perfFile(const char* line)
{
#if MC_LOG_LEVEL > 0
    std::FILE* f = std::fopen("./psp_perf.txt", "a");
    if (f) { std::fputs(line, f); std::fputc('\n', f); std::fclose(f); }
#else
    (void)line;
#endif
}

void pspPerfFlushPhases()
{
#if MC_LOG_LEVEL > 0
    char buf[256];
    auto ms60 = [](u64 us) -> float { return static_cast<float>(us) * (1.0f / 60000.0f); };
    u64 phaseSum = 0;
    // Sibling phases: 0-7 + 13,14 (Particles, WeatherClouds). 8-12 nested.
    // 15,16 PreRender/PostRender are siblings of renderWorld inside the render
    // window; include them to avoid dumping them into "other".
    for (int i = 0; i < 8; ++i) phaseSum += s_phaseUs[i];
    phaseSum += s_phaseUs[13] + s_phaseUs[14] + s_phaseUs[15] + s_phaseUs[16];
    const u64 otherUs =
        (s_renderWinUs > phaseSum) ? (s_renderWinUs - phaseSum) : 0;
    std::snprintf(buf, sizeof(buf),
        "[PSP PHASE] sky=%.2f frustum=%.2f build=%.2f opaque=%.2f ents=%.2f transp=%.2f hand=%.2f hud=%.2f "
        "part=%.2f cld=%.2f pre=%.2f post=%.2f other=%.2f mesh=%.2fms/%d",
        ms60(s_phaseUs[0]), ms60(s_phaseUs[1]), ms60(s_phaseUs[2]), ms60(s_phaseUs[3]),
        ms60(s_phaseUs[4]), ms60(s_phaseUs[5]), ms60(s_phaseUs[6]), ms60(s_phaseUs[7]),
        ms60(s_phaseUs[13]), ms60(s_phaseUs[14]),
        ms60(s_phaseUs[15]), ms60(s_phaseUs[16]), ms60(otherUs),
        ms60(s_meshUs), s_meshCount / 60);
    MC_LOG_INFO("perf", "%s\n", buf);
    perfFile(buf);
    char diag[256];
    std::snprintf(diag, sizeof(diag),
        "[PSP DIAG] setup=%.2f cldFog=%.2f cldRender=%.2f cldFog2=%.2f handClear=%.2f fog=%.2f",
        ms60(s_diagUs[0]), ms60(s_diagUs[1]), ms60(s_diagUs[2]), ms60(s_diagUs[3]), ms60(s_diagUs[4]), ms60(s_diagUs[6]));
    MC_LOG_INFO("perf", "%s\n", diag);
    perfFile(diag);
    // Per-name tick spans (average ms over the flush window).
    {
        int off = std::snprintf(s_tickLine, sizeof(s_tickLine), "[PSP TICK]");
        for (int i = 0; i < PSP_TICK_PHASE_COUNT && off < static_cast<int>(sizeof(s_tickLine)); ++i)
        {
            off += std::snprintf(s_tickLine + off, sizeof(s_tickLine) - off,
                                 " %s=%.2f", k_tickPhaseNames[i], ms60(s_tickPhaseUs[i]));
        }
        MC_LOG_INFO("perf", "%s\n", s_tickLine);
        perfFile(s_tickLine);
    }
#endif
    for (int i=0;i<20;++i) s_phaseUs[i]=0;
    for (int i=0;i<PSP_TICK_PHASE_COUNT;++i) s_tickPhaseUs[i]=0;
    for (int i=0;i<8;++i) s_diagUs[i]=0;
    s_meshUs=0; s_meshCount=0;
    s_renderWinUs=0;
}

std::uint32_t platformProfileRenderPhaseBegin()
{
#if MC_LOG_LEVEL > 0
    return static_cast<std::uint32_t>(nowUs());
#else
    return 0;
#endif
}
void platformProfileRenderPhaseEnd(std::uint32_t start, PlatformRenderPhase phase)
{
#if MC_LOG_LEVEL > 0
    const u32 end = static_cast<u32>(nowUs());
    const u32 dur = end - static_cast<u32>(start);
    int idx = static_cast<int>(phase);
    if (idx >= 0 && idx < 20)
        s_phaseUs[idx] += static_cast<u64>(dur);
#else
    (void)start;
    (void)phase;
#endif
}
void platformProfileTickPhase(const char* name, long long ns)
{
#if MC_LOG_LEVEL > 0
    if (name == nullptr || ns <= 0) return;
    for (int i = 0; i < PSP_TICK_PHASE_COUNT; ++i)
    {
        if (std::strcmp(name, k_tickPhaseNames[i]) == 0)
        {
            s_tickPhaseUs[i] += static_cast<u64>(ns / 1000LL);
            return;
        }
    }
    s_tickPhaseUs[PSP_TICK_PHASE_COUNT - 1] += static_cast<u64>(ns / 1000LL);
#else
    (void)name;
    (void)ns;
#endif
}
void platformProfileChunkBuild(long long, int) {}
void platformProfileChunkMeshPass(int, long long, int) {}
void platformProfileSnowColumn(bool, bool, int) {}
void platformProfilePopulatePhase(PlatformPopulatePhase, long long) {}
void platformProfileChunkLoad(long long) {}
void platformProfilePopulate(long long) {}
void platformProfileGenerate(long long) {}
void platformProfileMesh(long long ns)
{
#if MC_LOG_LEVEL > 0
    s_meshUs += static_cast<u64>(ns / 1000LL); ++s_meshCount;
#else
    (void)ns;
#endif
}
void platformProfileUnloadSave(long long) {}
void platformProfileTickUpdates(long long) {}
void platformProfileTickQueue(long long) {}
void platformProfileMobSpawn(long long) {}
void platformProfileSaveWorldInfo(long long) {}
void platformProfileMapStorage(long long) {}
void platformProfileChunkEvict(long long) {}
void platformProfileRenderWindowUs(long long us)
{
#if MC_LOG_LEVEL > 0
    if (us > 0) s_renderWinUs += static_cast<u64>(us);
#else
    (void)us;
#endif
}
void platformProfileDiag(const char* name, long long us)
{
#if MC_LOG_LEVEL > 0
    if (!name || us <= 0) return;
    for (int i = 0; i < 8; ++i)
        if (std::strcmp(name, k_diagNames[i]) == 0) { s_diagUs[i] += static_cast<u64>(us); return; }
#else
    (void)name;
    (void)us;
#endif
}

#endif // PSP_PLATFORM
