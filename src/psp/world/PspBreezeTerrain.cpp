#include "platform/PlatformConfig.h"

#if PLATFORM_PSP
#include "psp/world/PspBreezeTerrain.h"
#include "psp/world/DsiBreeze.h"
#include "net/minecraft/src/BiomeGenBase.h"
#include "net/minecraft/src/Block.h"

#include <cstdint>

namespace
{
using Word = std::uint32_t;

// Biomes whose shore is sand: ocean, plains, desert, hills, forest and jungle.
constexpr std::uint32_t kSandShore = 0x20001Fu;
constexpr std::uint32_t kShoreFlag = 1u << 24;
constexpr std::uint32_t kColdFlag  = 1u << 25;

constexpr std::uint8_t kBedrockRows[16] = {0, 3, 5, 7, 0, 3, 3, 7, 2, 1, 5, 3, 4, 7, 1, 3};

// Fast portable word-aligned column fill replacing ARM DsiBreezeKernel.s.
void pspBreezeFill(std::uint32_t *blocks, const std::uint8_t *heights,
                   std::uint32_t stone, std::uint32_t water)
{
    constexpr std::uint32_t kWaterWords = 63u / 4u; // y = 0..59 (words 0..14), plus partial word 15 (60..62)
    constexpr std::uint32_t kColWords   = 128u / 4u;
    const std::uint32_t waterMaskTop = 0x00FFFFFFu; // bytes 0,1,2 -> y=60,61,62

    for (int col = 0; col < 256; ++col)
    {
        std::uint32_t *dst = blocks + col * kColWords;
        const std::uint32_t h = heights[col]; // 1..120
        const std::uint32_t fullStone = h >> 2;
        const std::uint32_t remStone  = h & 3u;

        std::uint32_t w = 0;
        for (; w < fullStone; ++w)
            dst[w] = stone;

        if (remStone != 0)
        {
            const std::uint32_t sMask = (1u << (remStone * 8u)) - 1u;
            std::uint32_t val = stone & sMask;
            if (w < kWaterWords)
                val |= water & ~sMask;
            else if (w == kWaterWords)
                val |= (water & waterMaskTop) & ~sMask;
            dst[w++] = val;
        }

        for (; w < kWaterWords; ++w)
            dst[w] = water;

        if (w == kWaterWords)
            dst[w++] = water & waterMaskTop;

        for (; w < kColWords; ++w)
            dst[w] = 0u;
    }
}
} // namespace

void pspBreezeTerrain(int64_t seed, int_t chunkX, int_t chunkZ,
                      byte_t *blocks, byte_t biomeIds[256], byte_t columnTop[256])
{
    static int64_t s_cachedSeed = 0;
    static bool s_hasCachedKeys = false;
    static DsiBreeze::Keys s_cachedKeys{};
    if (!s_hasCachedKeys || s_cachedSeed != seed)
    {
        s_cachedSeed = seed;
        s_cachedKeys = DsiBreeze::keysFromSeed(seed);
        s_hasCachedKeys = true;
    }
    const DsiBreeze::Keys &keys = s_cachedKeys;
    DsiBreeze::ChunkPlan plan;
    DsiBreeze::planChunk(keys, static_cast<std::int32_t>(chunkX),
                         static_cast<std::int32_t>(chunkZ), plan);

    const std::uint8_t sandId      = static_cast<std::uint8_t>(Block::sand->blockID);
    const std::uint8_t sandstoneId = static_cast<std::uint8_t>(Block::sandStone->blockID);
    const std::uint8_t iceId       = static_cast<std::uint8_t>(Block::ice->blockID);
    const Word stone   = static_cast<Word>(Block::stone->blockID & 0xff) * 0x01010101u;
    const Word water   = static_cast<Word>(Block::waterStill->blockID & 0xff) * 0x01010101u;
    const Word bedrock = static_cast<Word>(Block::bedrock->blockID & 0xff) * 0x01010101u;
    const std::uint8_t bedrockId = static_cast<std::uint8_t>(bedrock);

    std::uint32_t surface[5][8];
    for (int_t a = 0; a < 5; ++a)
    {
        for (int_t b = 0; b < 5; ++b)
        {
            const std::uint32_t id = plan.lattice[a][b];
            const BiomeGenBase *const biome = BiomeGenBase::biomeList[id];
            surface[a][b] = id
                | (static_cast<std::uint32_t>(biome->topBlock & 0xff) << 8)
                | (static_cast<std::uint32_t>(biome->fillerBlock & 0xff) << 16)
                | ((((kSandShore >> id) & 1u) != 0) ? kShoreFlag : 0u)
                | (DsiBreeze::cold(id) ? kColdFlag : 0u);
        }
    }

    alignas(4) std::uint8_t heights[256];
    std::uint8_t shape[256];
    for (int_t a = 0; a < 5; ++a)
        for (int_t b = 0; b < 5; ++b)
            plan.detail[a][b] *= 85;

    for (int_t x = 0; x < 16; ++x)
    {
        const int_t a = x >> 2, fx = x & 3;
        std::int32_t row[5], fine[5];
        for (int_t b = 0; b < 5; ++b)
        {
            row[b]  = plan.height[a][b] * (4 - fx) + plan.height[a + 1][b] * fx;
            fine[b] = plan.detail[a][b] * (4 - fx) + plan.detail[a + 1][b] * fx;
        }
        std::uint8_t *height = heights + x * 16;
        std::uint8_t *columnShape = shape + x * 16;
        std::uint8_t *colTop = reinterpret_cast<std::uint8_t *>(columnTop) + x * 16;
        for (int_t b = 0; b < 4; ++b)
        {
            std::int32_t at = row[b] * 4, noise = fine[b] * 4;
            const std::int32_t step = row[b + 1] - row[b];
            const std::int32_t noiseStep = fine[b + 1] - fine[b];
            for (int_t fz = 0; fz < 4; ++fz, at += step, noise += noiseStep)
            {
                const std::uint32_t h = static_cast<std::uint32_t>(at) >> 20;
                *height++ = static_cast<std::uint8_t>(h);
                *colTop++ = static_cast<std::uint8_t>(h < 62u ? 62u : h);
                *columnShape++ = static_cast<std::uint8_t>(((noise + 0xC00000) >> 18) | (noise > -1536 * 85 * 16 ? 0x80 : 0));
            }
        }
    }

    pspBreezeFill(reinterpret_cast<std::uint32_t *>(blocks), heights, stone, water);

    std::uint32_t hashZ[16];
    for (int_t z = 0; z < 16; ++z)
        hashZ[z] = static_cast<std::uint32_t>(chunkZ * 16 + z) * 0x85EBCA77u;

    Word bedrockWords[16];
    for (int_t i = 0; i < 16; ++i)
    {
        const std::uint32_t rows = (static_cast<std::uint32_t>(kBedrockRows[i]) << 1) | 1u;
        Word mask = 0;
        for (int_t y = 0; y < 4; ++y)
            if ((rows >> y) & 1u)
                mask |= 0xFFu << (8 * y);
        bedrockWords[i] = stone ^ (mask & (stone ^ bedrock));
    }

    std::uint8_t *bytes = reinterpret_cast<std::uint8_t *>(blocks);
    const std::uint8_t *height = heights;
    const std::uint8_t *columnShape = shape;
    for (int_t x = 0; x < 16; ++x)
    {
        const std::uint32_t hashX = (static_cast<std::uint32_t>(chunkX * 16 + x) * 0x9E3779B1u) ^ keys.column;
        std::uint8_t *ids = reinterpret_cast<std::uint8_t *>(biomeIds) + x;
        for (int_t z = 0; z < 16; ++z, bytes += 128, ids += 16)
        {
            const int_t h = *height++;
            const std::uint32_t form = *columnShape++;
            std::uint32_t bits = hashX ^ hashZ[z];
            bits ^= bits >> 15;
            bits *= 0x2C1B3C6Du;
            bits ^= bits >> 13;
            const std::uint32_t at = surface[DsiBreeze::pickX(bits, x)][DsiBreeze::pickZ(bits, z)];
            *ids = static_cast<std::uint8_t>(at);

            std::uint32_t top = at >> 8;
            std::uint32_t filler = at >> 16;
            if (static_cast<std::uint32_t>(h - 59) <= 4u && (at & kShoreFlag) != 0 && (form & 0x80u) != 0)
                top = filler = sandId;
            bytes[h] = static_cast<std::uint8_t>(h < 62 ? filler : top);

            int_t depth = static_cast<int_t>(((form & 0x7Fu) + ((bits >> 24) & 15u)) >> 4);
            if (depth > h - 1)
                depth = h - 1;
            std::uint8_t *const under = bytes + h;
            switch (depth)
            {
            case 5: under[-5] = static_cast<std::uint8_t>(filler); [[fallthrough]];
            case 4: under[-4] = static_cast<std::uint8_t>(filler); [[fallthrough]];
            case 3: under[-3] = static_cast<std::uint8_t>(filler); [[fallthrough]];
            case 2: under[-2] = static_cast<std::uint8_t>(filler); [[fallthrough]];
            case 1: under[-1] = static_cast<std::uint8_t>(filler); [[fallthrough]];
            default: break;
            }
            if (static_cast<std::uint8_t>(filler) == sandId)
            {
                for (int_t y = h - depth - 1, extra = static_cast<int_t>((bits >> 14) & 3u); y > 0 && extra-- > 0; --y)
                    bytes[y] = sandstoneId;
            }
            if (h < 62 && (at & kColdFlag) != 0)
                bytes[62] = iceId;

            *reinterpret_cast<Word *>(bytes) = bedrockWords[bits & 15u];
            if ((bits & 0xF0u) < 0x30u)
                bytes[4] = bedrockId;
        }
    }
}
#endif // PLATFORM_PSP
