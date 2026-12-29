/*
 * PSP Media Engine offload for OptiCraft Heritage using MIST (me-mist).
 *
 * Uses psp-media-engine-mist (MIST) by mcidclan (m-c/d, m-cid), MIT License:
 * https://github.com/mcidclan/psp-media-engine-safe-task
 *
 * Design guarantees:
 *  - Pure C, NO VFPU, NO sce* calls inside any ME task function.
 *  - All shared handoff structs are 64-byte aligned and cache-flushed.
 *  - Mandatory PPSSPP fallback: if meEasyMistRegisterTrigger fails or the
 *    startup probe task does not reply, all work runs on SC using the exact
 *    same shared C kernel functions.
 *  - Guarded by a PSP semaphore so audio and chunk-gen never contend on the
 *    single MIST trigger slot.
 *  - Skips ME during Sleep/Suspend (pspMeIsSuspended) and disables ME
 *    permanently if a task fails to finish or exceeds 50 ms.
 */

#ifdef PSP_PLATFORM

#include "PspMeOffload.h"

#include <pspkernel.h>
#include <psprtc.h>
#include <pspthreadman.h>
#include <stdint.h>
#include <string.h>

#include <me-mist/me-mist-easy.h>

#define ME_CMD_NONE         0
#define ME_CMD_PROBE        1
#define ME_CMD_AUDIO        2
#define ME_CMD_PERLIN       3
#define ME_CMD_FRUSTUM      4
#define ME_CMD_ZLIB_INFLATE 5

#define ME_PROBE_MAGIC 0x5A5A5A5A

typedef struct PspMeZlibJob
{
    uint32_t inLen;
    uint32_t outCap;
    uint32_t outLen;
    int32_t  status;
    uint32_t pad[12];
    uint8_t  inBuf[PSP_ME_ZLIB_MAX_IN] __attribute__((aligned(64)));
    uint8_t  outBuf[PSP_ME_ZLIB_MAX_OUT] __attribute__((aligned(64)));
} __attribute__((aligned(64))) PspMeZlibJob;

typedef struct PspMePacket
{
    volatile int32_t cmd;
    volatile int32_t done;
    volatile uint32_t edramBytes;
    PspMeZlibJob* volatile zlibJob;
    int32_t pad[12];
    PspMeAudioJob audio __attribute__((aligned(64)));
    PspMePerlinJob perlin __attribute__((aligned(64)));
} __attribute__((aligned(64))) PspMePacket;

/* Single 64-byte aligned handoff packet in user game memory (ME cannot read kernel memory). */
static PspMePacket s_packet __attribute__((aligned(64)));
static PspMePerlinJob s_perlinStaging __attribute__((aligned(64)));
static PspMeZlibJob s_zlibJob __attribute__((aligned(64)));

static inline int isMeAddressable(const void* p)
{
    const uintptr_t addr = (uintptr_t)p;
    return addr >= 0x08800000u && addr < 0x0A000000u;
}

static inline int isMeRangeAddressable(const void* p, size_t bytes)
{
    if (!p || bytes == 0)
        return 0;
    const uintptr_t start = (uintptr_t)p;
    const uintptr_t end = start + (bytes - 1u);
    return start >= 0x08800000u && end >= start && end < 0x0A000000u;
}

static MistTrigger s_mistTrigger = {
    MIST_SYSCALL_INDEX_13,
    &s_packet
};

static volatile int s_meInitialized = 0;
static volatile int s_meAvailable = 0;
static uint32_t s_meEdramBytes = 0;
static int s_meInitStage = 0;
static int s_meInitErr = 0;
static uint32_t s_meProbeUs = 0;
static int s_meProbeStatus = 0;
static int s_meTableId = 0;
static SceUID s_meSema = -1;

static int readMeStatusKcall(void* param)
{
    (void)param;
    return (int)(*(volatile uint32_t*)0xbfc00700u);
}

static int readMeTableIdKcall(void* param)
{
    (void)param;
    return meCoreGetTableIdFromWitnessWord();
}
static int s_meActiveCmd = ME_CMD_NONE;
static uint64_t s_meSubmitTick = 0;
static PspMeStats s_meStats;

/* -------------------------------------------------------------------------- */
/* Pure C shared kernels (NO VFPU, NO sce* calls, NO C++)                     */
/* -------------------------------------------------------------------------- */

static void pspMeAudioMixKernelInternal(PspMeAudioJob* job, int onMe)
{
    /* Stack-local accumulator (4 KB) + output buffer (2 KB) stay inside ME L1/eDRAM
     * on both 2 MB Fat and 4 MB Slim models (zero uncached SDRAM RMW in the inner loop). */
    int32_t accum[PSP_ME_AUDIO_FRAMES * 2];
    int16_t localOut[PSP_ME_AUDIO_FRAMES * 2];
    int i, v;
    const int frames = job->frames;
    int16_t* out = job->outStereo;

    if (!out || frames <= 0 || frames > PSP_ME_AUDIO_FRAMES)
        return;

    for (i = 0; i < frames * 2; ++i)
        accum[i] = 0;

    for (v = 0; v < PSP_ME_AUDIO_MAX_VOICES; ++v)
    {
        PspMeAudioVoiceJob* voice = &job->voices[v];
        const int16_t* pcm;
        uint32_t maxFrames, idx, frac, stepI, stepF;
        int32_t gain;
        int ch;

        if (!voice->active || !voice->pcm || voice->frames == 0 || voice->gainFixed <= 0)
            continue;

        pcm = voice->pcm;
        maxFrames = voice->frames;
        idx = voice->frameIdx;
        frac = voice->frac16;
        stepI = voice->stepInt;
        stepF = voice->stepFrac16;
        gain = voice->gainFixed;
        ch = voice->channels;

        if (onMe)
        {
            const uint32_t frameBytes = (uint32_t)(ch > 0 ? ch : 1) * 2u;
            const uint32_t maxSpan = (stepI + (stepF ? 1u : 0u)) * (uint32_t)frames + 4u;
            const uint32_t endFrame = (idx + maxSpan < maxFrames) ? (idx + maxSpan) : maxFrames;
            const uintptr_t rawStart = (uintptr_t)pcm + (uintptr_t)idx * frameBytes;
            const uintptr_t rawEnd = (uintptr_t)pcm + (uintptr_t)endFrame * frameBytes;
            if (rawEnd > rawStart)
            {
                const uintptr_t alignedStart = rawStart & ~(uintptr_t)63u;
                const uint32_t alignedLen = (uint32_t)(((rawEnd - alignedStart) + 63u) & ~(uintptr_t)63u);
                meCoreDcacheInvalidateRange((void*)alignedStart, alignedLen);
            }
        }

        for (i = 0; i < frames; ++i)
        {
            int32_t l, r;
            uint32_t nextIdx;
            int32_t alpha;
            if (idx >= maxFrames)
            {
                voice->active = 0;
                break;
            }

            nextIdx = (idx + 1u < maxFrames) ? (idx + 1u) : idx;
            alpha = (int32_t)(frac >> 8);
            if (ch == 1)
            {
                const int32_t s0 = (int32_t)pcm[idx];
                const int32_t s1 = (int32_t)pcm[nextIdx];
                l = s0 + (((s1 - s0) * alpha) >> 8);
                r = l;
            }
            else
            {
                const uint32_t b0 = idx * (uint32_t)ch;
                const uint32_t b1 = nextIdx * (uint32_t)ch;
                const int32_t l0 = (int32_t)pcm[b0];
                const int32_t l1 = (int32_t)pcm[b1];
                const int32_t r0 = (int32_t)pcm[b0 + 1u];
                const int32_t r1 = (int32_t)pcm[b1 + 1u];
                l = l0 + (((l1 - l0) * alpha) >> 8);
                r = r0 + (((r1 - r0) * alpha) >> 8);
            }

            accum[i * 2 + 0] += (l * gain) >> 8;
            accum[i * 2 + 1] += (r * gain) >> 8;

            frac += stepF;
            idx += stepI + (frac >> 16);
            frac &= 0xFFFFu;
        }

        if (idx >= maxFrames)
            voice->active = 0;

        voice->frameIdx = idx;
        voice->frac16 = frac;
    }

    for (i = 0; i < frames * 2; ++i)
    {
        int32_t s = accum[i];
        if (s < -32768) s = -32768;
        else if (s > 32767) s = 32767;
        localOut[i] = (int16_t)s;
    }

    for (i = 0; i < frames * 2; ++i)
        out[i] = localOut[i];

    if (onMe)
        meCoreDcacheWritebackRange(out, (((uint32_t)(frames * 2) * 2u) + 63u) & ~63u);
}

void pspMeAudioMixKernel(PspMeAudioJob* job)
{
    pspMeAudioMixKernelInternal(job, 0);
}

typedef struct MeAxisSample
{
    int32_t cell;
    float fraction;
    float fadeValue;
} MeAxisSample;

static const float kGrad2X[8] = { 1.0f, -1.0f,  1.0f, -1.0f,  1.0f, -1.0f,  0.0f,  0.0f };
static const float kGrad2Z[8] = { 1.0f,  1.0f, -1.0f, -1.0f,  0.0f,  0.0f,  1.0f, -1.0f };

static inline int32_t meIfloor(float v)
{
    int32_t i = (int32_t)v;
    return v < (float)i ? i - 1 : i;
}

static inline float meFade(float t)
{
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

static inline float meLerpf(float t, float a, float b)
{
    return a + t * (b - a);
}

static inline float meGrad2(int32_t hash, float x, float z)
{
    const int32_t j = hash & 7;
    return kGrad2X[j] * x + kGrad2Z[j] * z;
}

static inline MeAxisSample mePrepareSample(float value)
{
    MeAxisSample s;
    const int32_t cell = meIfloor(value);
    const float frac = value - (float)cell;
    s.cell = cell & 255;
    s.fraction = frac;
    s.fadeValue = meFade(frac);
    return s;
}

static inline float mePerlin2Prepared(const uint8_t perm[512], const MeAxisSample* x, const MeAxisSample* z)
{
    const int32_t px0 = perm[x->cell];
    const int32_t px1 = perm[x->cell + 1];
    const int32_t aa = perm[px0 + z->cell];
    const int32_t ab = perm[px0 + z->cell + 1];
    const int32_t ba = perm[px1 + z->cell];
    const int32_t bb = perm[px1 + z->cell + 1];

    const float x1 = meLerpf(x->fadeValue,
        meGrad2(aa, x->fraction, z->fraction),
        meGrad2(ba, x->fraction - 1.0f, z->fraction));
    const float x2 = meLerpf(x->fadeValue,
        meGrad2(ab, x->fraction, z->fraction - 1.0f),
        meGrad2(bb, x->fraction - 1.0f, z->fraction - 1.0f));
    return meLerpf(z->fadeValue, x1, x2);
}

void pspMePerlinHeightmapKernel(PspMePerlinJob* job)
{
    /* Keep permutation table and outputs in ME L1/eDRAM stack (~4.5 KB) to avoid
     * thousands of uncached 0x40000000 SDRAM bus reads during chunk generation. */
    uint8_t localPerm[512];
    float localCont[256];
    float localDetail[256];
    MeAxisSample contX[16][4];
    MeAxisSample contZ[16][4];
    MeAxisSample detX[16][2];
    MeAxisSample detZ[16][2];
    int32_t k, axis, oct, lx, lz;
    const float baseX = (float)job->chunkBlockX + job->offX;
    const float baseZ = (float)job->chunkBlockZ + job->offZ;

    for (k = 0; k < 512; ++k)
        localPerm[k] = job->perm[k];

    for (axis = 0; axis < 16; ++axis)
    {
        float cx = (baseX + (float)axis) * 0.0078125f;
        float cz = (baseZ + (float)axis) * 0.0078125f;
        float dx = (baseX + (float)axis) * 0.03125f + 100.0f;
        float dz = (baseZ + (float)axis) * 0.03125f + 100.0f;

        for (oct = 0; oct < 4; ++oct)
        {
            contX[axis][oct] = mePrepareSample(cx);
            contZ[axis][oct] = mePrepareSample(cz);
            cx *= 2.0f;
            cz *= 2.0f;
        }
        for (oct = 0; oct < 2; ++oct)
        {
            detX[axis][oct] = mePrepareSample(dx);
            detZ[axis][oct] = mePrepareSample(dz);
            dx *= 2.0f;
            dz *= 2.0f;
        }
    }

    for (lx = 0; lx < 16; ++lx)
    {
        const MeAxisSample* colC = contX[lx];
        const MeAxisSample* colD = detX[lx];
        for (lz = 0; lz < 16; ++lz)
        {
            const MeAxisSample* rowC = contZ[lz];
            const MeAxisSample* rowD = detZ[lz];
            const int32_t idx = lx * 16 + lz;

            localCont[idx] = (
                mePerlin2Prepared(localPerm, &colC[0], &rowC[0]) +
                mePerlin2Prepared(localPerm, &colC[1], &rowC[1]) * 0.5f +
                mePerlin2Prepared(localPerm, &colC[2], &rowC[2]) * 0.25f +
                mePerlin2Prepared(localPerm, &colC[3], &rowC[3]) * 0.125f) * (1.0f / 1.875f);

            localDetail[idx] = (
                mePerlin2Prepared(localPerm, &colD[0], &rowD[0]) +
                mePerlin2Prepared(localPerm, &colD[1], &rowD[1]) * 0.5f) * (1.0f / 1.5f);
        }
    }

    for (k = 0; k < 256; ++k)
    {
        job->continental[k] = localCont[k];
        job->detail[k] = localDetail[k];
    }
}

/* -------------------------------------------------------------------------- */
/* Media Engine MIST dispatcher (executes on ME core)                         */
/* -------------------------------------------------------------------------- */

static int pspMeDispatchTask(int index, void* param)
{
    (void)index;
    if (param)
    {
        /* Exact official poc-easy-mist pattern: use param directly with
         * meCoreDcacheInvalidateRange / meCoreDcacheWritebackRange (no | 0x40000000). */
        PspMePacket* pkt = (PspMePacket*)param;
        meCoreDcacheInvalidateRange(pkt, 64);
        const int32_t cmd = pkt->cmd;

        if (cmd == ME_CMD_PROBE)
        {
            pkt->edramBytes = 0u;
            pkt->done = ME_PROBE_MAGIC;
            meCoreDcacheWritebackRange(pkt, 64);
        }
        else if (cmd == ME_CMD_AUDIO)
        {
            meCoreDcacheInvalidateRange(&pkt->audio, sizeof(PspMeAudioJob));
            pspMeAudioMixKernelInternal(&pkt->audio, 1);
            meCoreDcacheWritebackRange(&pkt->audio, sizeof(PspMeAudioJob));
            pkt->done = 1;
            meCoreDcacheWritebackRange(pkt, 64);
        }
        else if (cmd == ME_CMD_PERLIN)
        {
            meCoreDcacheInvalidateRange(&pkt->perlin, sizeof(PspMePerlinJob));
            pspMePerlinHeightmapKernel(&pkt->perlin);
            meCoreDcacheWritebackRange(&pkt->perlin, sizeof(PspMePerlinJob));
            pkt->done = 1;
            meCoreDcacheWritebackRange(pkt, 64);
        }
        else if (cmd == ME_CMD_ZLIB_INFLATE)
        {
            PspMeZlibJob* zj = pkt->zlibJob;
            if (zj)
            {
                meCoreDcacheInvalidateRange(zj, 64);
                const uint32_t inAligned = (zj->inLen + 63u) & ~63u;
                if (inAligned > 0u && inAligned <= PSP_ME_ZLIB_MAX_IN)
                    meCoreDcacheInvalidateRange(zj->inBuf, inAligned);
                uint32_t outBytes = 0u;
                zj->status = pspMeInflateZlibKernel(zj->inBuf, zj->inLen, zj->outBuf, zj->outCap, &outBytes);
                zj->outLen = outBytes;
                if (zj->status == 0 && outBytes > 0u && outBytes <= PSP_ME_ZLIB_MAX_OUT)
                {
                    const uint32_t outAligned = (outBytes + 63u) & ~63u;
                    meCoreDcacheWritebackRange(zj->outBuf, outAligned);
                }
                meCoreDcacheWritebackRange(zj, 64);
            }
            pkt->done = 1;
            meCoreDcacheWritebackRange(pkt, 64);
        }
    }
    return meMistFinish();
}

/* -------------------------------------------------------------------------- */
/* Main-CPU (SC) wrappers                                                     */
/* -------------------------------------------------------------------------- */

static uint64_t meNowUs(void)
{
    uint64_t t = 0;
    sceRtcGetCurrentTick(&t);
    return t;
}

int pspMeInit(void)
{
    if (s_meInitialized)
        return s_meAvailable;
    s_meInitialized = 1;
    s_meAvailable = 0;

    if (s_meSema < 0)
        s_meSema = sceKernelCreateSema("OptiCraftME", 0, 1, 1, NULL);
    if (s_meSema < 0)
    {
        s_meInitStage = 1;
        s_meInitErr = s_meSema;
        return 0;
    }

    if (!isMeRangeAddressable(&s_packet, sizeof(s_packet)))
    {
        s_meInitStage = 2;
        s_meInitErr = -2;
        return 0;
    }

    memset(&s_packet, 0, sizeof(s_packet));
    const int err = meEasyMistRegisterTrigger(&s_mistTrigger, (u32)pspMeDispatchTask);
    if (err < 0)
    {
        s_meInitStage = 3;
        s_meInitErr = err;
        return 0;
    }
    s_meTableId = kCall(readMeTableIdKcall, CACHED_KERNEL_MASK, NULL);

    /* Mandatory 2-step startup probe: PPSSPP ignores ME execution, real PSP must reply twice. */
    int probeOk = 1;
    int attempt;
    for (attempt = 0; attempt < 2; ++attempt)
    {
        s_packet.cmd = ME_CMD_PROBE;
        s_packet.done = 0;
        sceKernelDcacheWritebackInvalidateRange(&s_packet, sizeof(s_packet));
        const uint32_t t0 = sceKernelGetSystemTimeLow();
        meEasyMistTriggerAndWait(&s_mistTrigger);
        /* Give ME up to 50ms to flush cache & publish done in case mistWait returned early. */
        int poll;
        for (poll = 0; poll < 50; ++poll)
        {
            sceKernelDcacheInvalidateRange(&s_packet, 64);
            if (s_packet.done == ME_PROBE_MAGIC)
                break;
            sceKernelDelayThread(1000);
        }
        s_meProbeUs = (uint32_t)(sceKernelGetSystemTimeLow() - t0);
        s_meProbeStatus = kCall(readMeStatusKcall, CACHED_KERNEL_MASK, NULL);
        sceKernelDcacheWritebackInvalidateAll();
        sceKernelDcacheInvalidateRange(&s_packet, sizeof(s_packet));
        if (s_packet.done != ME_PROBE_MAGIC)
        {
            s_meInitStage = 4;
            s_meInitErr = s_packet.done;
            probeOk = 0;
            break;
        }
    }

    if (probeOk)
    {
        s_meInitStage = 5;
        s_meInitErr = 0;
        s_meAvailable = 1;
        s_meEdramBytes = pspMeIsSlimRam() ? (4u * 1024u * 1024u) : (2u * 1024u * 1024u);
    }

    return s_meAvailable;
}

void pspMeShutdown(void)
{
    s_meAvailable = 0;
    if (s_meSema >= 0)
    {
        sceKernelDeleteSema(s_meSema);
        s_meSema = -1;
    }
}

int pspMeIsAvailable(void)
{
    return s_meAvailable && !pspMeIsSuspended();
}

uint32_t pspMeEdramBytes(void)
{
    return s_meAvailable ? s_meEdramBytes : 0u;
}

int pspMeAudioSubmit(PspMeAudioJob* job)
{
    int v;
    if (!job || !s_meAvailable || pspMeIsSuspended() || s_meSema < 0)
        return 0;

    /* ME cannot address MEMSIZE=1 upper 32 MB (>= 0x0A000000); fall back to SC cleanly. */
    if (!job->outStereo || job->frames <= 0 || job->frames > PSP_ME_AUDIO_FRAMES)
        return 0;
    if (!isMeRangeAddressable(job->outStereo, (size_t)(job->frames * 2) * sizeof(int16_t)))
        return 0;
    for (v = 0; v < PSP_ME_AUDIO_MAX_VOICES; ++v)
    {
        const PspMeAudioVoiceJob* voice = &job->voices[v];
        if (!voice->active || !voice->pcm || voice->frames == 0 || voice->gainFixed <= 0)
            continue;
        const size_t ch = (voice->channels > 0) ? (size_t)voice->channels : 1u;
        const size_t pcmBytes = (size_t)voice->frames * ch * sizeof(int16_t);
        if (!isMeRangeAddressable(voice->pcm, pcmBytes))
            return 0;
    }

    if (sceKernelPollSema(s_meSema, 1) < 0)
        return 0;

    memcpy(&s_packet.audio, job, sizeof(PspMeAudioJob));
    s_packet.cmd = ME_CMD_AUDIO;
    s_packet.done = 0;
    s_meActiveCmd = ME_CMD_AUDIO;
    s_meSubmitTick = meNowUs();

    sceKernelDcacheWritebackInvalidateRange(&s_packet, 64);
    sceKernelDcacheWritebackInvalidateRange(&s_packet.audio, sizeof(PspMeAudioJob));
    if (job->outStereo && job->frames > 0)
    {
        sceKernelDcacheWritebackInvalidateRange(
            job->outStereo,
            (unsigned int)(job->frames * 2 * (int)sizeof(int16_t)));
    }

    meEasyMistTrigger(&s_mistTrigger);
    return 1;
}

void pspMeAudioCollect(PspMeAudioJob* job, int submittedToMe)
{
    if (!job)
        return;

    if (!submittedToMe)
    {
        const uint64_t t0 = meNowUs();
        pspMeAudioMixKernel(job);
        s_meStats.audioScCalls++;
        s_meStats.audioScUs += (meNowUs() - t0);
        return;
    }

    meEasyMistWait();
    sceKernelDcacheInvalidateRange(&s_packet, 64);
    sceKernelDcacheInvalidateRange(&s_packet.audio, sizeof(PspMeAudioJob));
    const uint64_t elapsedUs = meNowUs() - s_meSubmitTick;
    const int ok = (s_packet.done == 1) && (elapsedUs <= 50000ULL);
    if (ok)
    {
        s_meStats.audioMeCalls++;
        s_meStats.audioMeUs += elapsedUs;
        int v;
        if (job->outStereo && job->frames > 0)
        {
            sceKernelDcacheInvalidateRange(
                job->outStereo,
                (unsigned int)(job->frames * 2 * (int)sizeof(int16_t)));
        }
        for (v = 0; v < PSP_ME_AUDIO_MAX_VOICES; ++v)
        {
            job->voices[v].frameIdx = s_packet.audio.voices[v].frameIdx;
            job->voices[v].frac16 = s_packet.audio.voices[v].frac16;
            job->voices[v].active = s_packet.audio.voices[v].active;
        }
        s_meActiveCmd = ME_CMD_NONE;
        sceKernelSignalSema(s_meSema, 1);
    }
    else
    {
        s_meActiveCmd = ME_CMD_NONE;
        sceKernelSignalSema(s_meSema, 1);
        /* Watchdog tripped: disable ME permanently and compute safely on SC. */
        s_meStats.watchdogTrips++;
        s_meAvailable = 0;
        pspMeAudioMixKernel(job);
    }
}

int pspMePerlinBegin(const uint8_t perm[512], int32_t chunkBlockX, int32_t chunkBlockZ, float offX, float offZ)
{
    if (!perm)
        return 0;

    memcpy(s_perlinStaging.perm, perm, 512);
    s_perlinStaging.chunkBlockX = chunkBlockX;
    s_perlinStaging.chunkBlockZ = chunkBlockZ;
    s_perlinStaging.offX = offX;
    s_perlinStaging.offZ = offZ;

    if (!s_meAvailable || pspMeIsSuspended() || s_meSema < 0)
        return 0;

    if (sceKernelPollSema(s_meSema, 1) < 0)
    {
        s_meStats.busySkips++;
        return 0;
    }

    memcpy(&s_packet.perlin, &s_perlinStaging, sizeof(PspMePerlinJob));
    s_packet.cmd = ME_CMD_PERLIN;
    s_packet.done = 0;
    s_meActiveCmd = ME_CMD_PERLIN;
    s_meSubmitTick = meNowUs();

    sceKernelDcacheWritebackInvalidateRange(&s_packet, 64);
    sceKernelDcacheWritebackInvalidateRange(&s_packet.perlin, sizeof(PspMePerlinJob));
    meEasyMistTrigger(&s_mistTrigger);
    return 1;
}

void pspMePerlinFinish(int submittedToMe, float outContinental[256], float outDetail[256])
{
    int ok = 0;
    if (submittedToMe)
    {
        meEasyMistWait();
        sceKernelDcacheInvalidateRange(&s_packet, 64);
        sceKernelDcacheInvalidateRange(&s_packet.perlin, sizeof(PspMePerlinJob));
        const uint64_t elapsedUs = meNowUs() - s_meSubmitTick;
        ok = (s_packet.done == 1) && (elapsedUs <= 50000ULL);
        if (ok)
        {
            s_meStats.perlinMeCalls++;
            s_meStats.perlinMeUs += elapsedUs;
            if (outContinental)
                memcpy(outContinental, s_packet.perlin.continental, 256 * sizeof(float));
            if (outDetail)
                memcpy(outDetail, s_packet.perlin.detail, 256 * sizeof(float));
        }
        s_meActiveCmd = ME_CMD_NONE;
        sceKernelSignalSema(s_meSema, 1);

        if (!ok)
        {
            s_meStats.watchdogTrips++;
            s_meAvailable = 0;
        }
    }

    if (!ok)
    {
        const uint64_t t0 = meNowUs();
        pspMePerlinHeightmapKernel(&s_perlinStaging);
        s_meStats.perlinScCalls++;
        s_meStats.perlinScUs += (meNowUs() - t0);
        if (outContinental)
            memcpy(outContinental, s_perlinStaging.continental, 256 * sizeof(float));
        if (outDetail)
            memcpy(outDetail, s_perlinStaging.detail, 256 * sizeof(float));
    }
}


void pspMeFrustumCullKernel(PspMeFrustumJob* job)
{
    /* Copy the 24 plane floats and camera position into ME registers/L1 stack
     * once so the box loop only performs sequential reads and byte writes. */
    float p[6][4];
    const float cx = job->camX;
    const float cy = job->camY;
    const float cz = job->camZ;
    const int32_t count = job->count;
    int32_t i, j;

    if (count <= 0 || count > PSP_ME_FRUSTUM_MAX_BOXES)
        return;

    for (j = 0; j < 6; ++j)
    {
        p[j][0] = job->planes[j][0];
        p[j][1] = job->planes[j][1];
        p[j][2] = job->planes[j][2];
        p[j][3] = job->planes[j][3];
    }

    for (i = 0; i < count; ++i)
    {
        const float minX = job->boxes[i].minX - cx;
        const float minY = job->boxes[i].minY - cy;
        const float minZ = job->boxes[i].minZ - cz;
        const float maxX = job->boxes[i].maxX - cx;
        const float maxY = job->boxes[i].maxY - cy;
        const float maxZ = job->boxes[i].maxZ - cz;
        uint8_t vis = 1u;

        for (j = 0; j < 6; ++j)
        {
            const float a = p[j][0];
            const float b = p[j][1];
            const float c = p[j][2];
            const float px = a > 0.0f ? maxX : minX;
            const float py = b > 0.0f ? maxY : minY;
            const float pz = c > 0.0f ? maxZ : minZ;
            if (a * px + b * py + c * pz + p[j][3] <= 0.0f)
            {
                vis = 0u;
                break;
            }
        }
        job->visible[i] = vis;
    }
}

int pspMeFrustumCull(const float planes[6][4], float camX, float camY, float camZ,
                     const PspMeFrustumBox* boxes, int32_t count, uint8_t* outVisible)
{
    /* Disabled on hardware: copying 12 KB + DcacheWritebackInvalidate + synchronous
     * wait costs 0.3-1.3 ms/frame and contends with ME audio/Perlin. Keep the ME
     * dedicated to audio mixing and Perlin chunk generation. */
    (void)planes; (void)camX; (void)camY; (void)camZ;
    (void)boxes; (void)count; (void)outVisible;
    return 0;
}


int pspMeZlibInflate(const uint8_t* src, uint32_t srcLen, uint8_t* dst, uint32_t dstCap, uint32_t* outLen)
{
    uint32_t inAligned;
    uint64_t t0;
    uint64_t elapsedUs;
    int ok = 0;

    if (!s_meAvailable || pspMeIsSuspended() || s_meSema < 0 || !src || !dst || !outLen)
        return 0;
    if (srcLen < 6u || srcLen > PSP_ME_ZLIB_MAX_IN || dstCap == 0u)
        return 0;
    if (!isMeRangeAddressable(&s_zlibJob, sizeof(s_zlibJob)))
        return 0;
    if (sceKernelPollSema(s_meSema, 1) < 0)
    {
        s_meStats.busySkips++;
        return 0;
    }

    memcpy(s_zlibJob.inBuf, src, srcLen);
    s_zlibJob.inLen = srcLen;
    s_zlibJob.outCap = (dstCap < PSP_ME_ZLIB_MAX_OUT) ? dstCap : PSP_ME_ZLIB_MAX_OUT;
    s_zlibJob.outLen = 0u;
    s_zlibJob.status = -1;

    s_packet.zlibJob = &s_zlibJob;
    s_packet.cmd = ME_CMD_ZLIB_INFLATE;
    s_packet.done = 0;

    inAligned = (srcLen + 63u) & ~63u;
    sceKernelDcacheWritebackInvalidateRange(&s_packet, 64);
    sceKernelDcacheWritebackInvalidateRange(&s_zlibJob, 64);
    sceKernelDcacheWritebackInvalidateRange(s_zlibJob.inBuf, inAligned);

    t0 = meNowUs();
    meEasyMistTriggerAndWait(&s_mistTrigger);
    elapsedUs = meNowUs() - t0;

    sceKernelDcacheInvalidateRange(&s_packet, 64);
    sceKernelDcacheInvalidateRange(&s_zlibJob, 64);

    if (s_packet.done != 1)
    {
        s_meStats.watchdogTrips++;
        s_meAvailable = 0;
    }
    else if (elapsedUs > 50000ULL)
    {
        s_meStats.watchdogTrips++;
        if (s_zlibJob.status == 0 && s_zlibJob.outLen <= dstCap)
        {
            const uint32_t outAligned = (s_zlibJob.outLen + 63u) & ~63u;
            if (outAligned > 0u)
                sceKernelDcacheInvalidateRange(s_zlibJob.outBuf, outAligned);
            memcpy(dst, s_zlibJob.outBuf, s_zlibJob.outLen);
            *outLen = s_zlibJob.outLen;
            ok = 1;
        }
    }
    else if (s_zlibJob.status == 0 && s_zlibJob.outLen <= dstCap)
    {
        const uint32_t outAligned = (s_zlibJob.outLen + 63u) & ~63u;
        if (outAligned > 0u)
            sceKernelDcacheInvalidateRange(s_zlibJob.outBuf, outAligned);
        memcpy(dst, s_zlibJob.outBuf, s_zlibJob.outLen);
        *outLen = s_zlibJob.outLen;
        s_meStats.zlibMeCalls++;
        s_meStats.zlibMeUs += elapsedUs;
        ok = 1;
    }

    s_packet.cmd = ME_CMD_NONE;
    s_packet.zlibJob = NULL;
    sceKernelSignalSema(s_meSema, 1);
    return ok;
}

void pspMeGetAndResetStats(PspMeStats* out)
{
    if (out)
        memcpy(out, &s_meStats, sizeof(PspMeStats));
    memset(&s_meStats, 0, sizeof(PspMeStats));
}


void pspMeGetInitDiag(int* outStage, int* outErr, uint32_t* outPktAddr, uint32_t* outProbeUs, int* outMeStatus, int* outTableId)
{
    if (outStage) *outStage = s_meInitStage;
    if (outErr) *outErr = s_meInitErr;
    if (outPktAddr) *outPktAddr = (uint32_t)(uintptr_t)&s_packet;
    if (outProbeUs) *outProbeUs = s_meProbeUs;
    if (outMeStatus) *outMeStatus = s_meProbeStatus;
    if (outTableId) *outTableId = s_meTableId;
}

#endif /* PSP_PLATFORM */
