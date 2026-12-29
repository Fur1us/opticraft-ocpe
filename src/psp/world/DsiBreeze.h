#pragma once

// Breeze ("Brisa"): the overworld generator written for the DS and the DSi. Integer
// arithmetic only, so both consoles build the same world bit for bit.
//
// Climate. Three fields -- continent, temperature, humidity -- of hashed value noise
// (two octaves each), worked out only on a grid of 8 blocks; a point between grid
// points takes their mean. The ten biomes of the OptiCraft generator come from the
// same threshold table (WorldChunkManagerFast.cpp). A column takes the biome of one of
// the lattice points (every 4 blocks) of its chunk next to it, chosen by a hash of the
// column: irregular borders, as the GenLayer zoom gave, at no cost.
//
// Shape. Each grid point takes its biome's height range (BiomeGenBase min/max),
// smoothed over its 3 x 3 neighbours (weights 1 2 1): no steps at biome borders.
// The height adds four octaves of the same noise (128 to 16 blocks) on the 4-block
// lattice; columns interpolate the lattice.
//
// Everything is a function of the world seed and the position: the generator
// (ChunkProviderGenerateBreeze.cpp) and every biome query (WorldChunkManager) agree.

#include <cstdint>

// The ARM9's ARM instruction set for the noise (the DS build is otherwise Thumb).
// DSI_BREEZE_SMALL: code run a few times per chunk or less (biome queries, the
// keys), kept small on the DSi's -O2 build too (its loops unrolled).
#if defined(__arm__)
#define DSI_BREEZE_ARM __attribute__((target("arm")))
#define DSI_BREEZE_SMALL __attribute__((optimize("Os")))
#else
#define DSI_BREEZE_ARM
#define DSI_BREEZE_SMALL
#endif

namespace DsiBreeze
{
using std::int32_t;
using std::int64_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

// Biome ids of the 1.2.5 registry.
enum : uint32_t
{
	kOcean = 0,
	kPlains = 1,
	kDesert = 2,
	kHills = 3,
	kForest = 4,
	kTaiga = 5,
	kSwamp = 6,
	kIcePlains = 12,
	kMushroom = 14,
	kJungle = 21
};

struct Keys
{
	uint32_t continent[2];
	uint32_t temperature[2];
	uint32_t humidity[2];
	uint32_t height[4];
	uint32_t column;
};

inline uint32_t splitMix(uint64_t &state)
{
	uint64_t z = (state += 0x9E3779B97F4A7C15ull);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return static_cast<uint32_t>((z ^ (z >> 31)) >> 32);
}

DSI_BREEZE_SMALL inline Keys keysFromSeed(int64_t seed)
{
	uint64_t state = static_cast<uint64_t>(seed) ^ 0x42726565ull; // "Bree"
	Keys k;
	k.continent[0] = splitMix(state);
	k.continent[1] = splitMix(state);
	k.temperature[0] = splitMix(state);
	k.temperature[1] = splitMix(state);
	k.humidity[0] = splitMix(state);
	k.humidity[1] = splitMix(state);
	for (uint32_t &h : k.height)
		h = splitMix(state);
	k.column = splitMix(state);
	return k;
}

// A noise lattice value: about -4096..4095.
inline int32_t corner(uint32_t key, int32_t x, int32_t z)
{
	uint32_t h = key ^ (static_cast<uint32_t>(x) * 0x9E3779B1u) ^ (static_cast<uint32_t>(z) * 0x85EBCA77u);
	h ^= h >> 15;
	h *= 0x2C1B3C6Du;
	h ^= h >> 12;
	h *= 0x297A2D39u;
	return static_cast<int32_t>(h) >> 19;
}

// A column's own bits: the biome pick (top 4), the surface depth and the bedrock.
inline uint32_t columnHash(uint32_t key, int32_t x, int32_t z)
{
	uint32_t h = (static_cast<uint32_t>(x) * 0x9E3779B1u) ^ (static_cast<uint32_t>(z) * 0x85EBCA77u) ^ key;
	h ^= h >> 15;
	h *= 0x2C1B3C6Du;
	return h ^ (h >> 13);
}

// Smoothstep of f / 256 (f = 0..255), in 16.16.
inline int32_t fade(int32_t f)
{
	return (f * f * (768 - 2 * f)) >> 8;
}

// Each octave's lattice is shifted by its key (0..1023 blocks), so the octaves'
// cell borders do not line up.
inline int32_t offsetX(uint32_t key) { return static_cast<int32_t>(key >> 22); }
inline int32_t offsetZ(uint32_t key) { return static_cast<int32_t>((key >> 12) & 1023); }

inline int32_t lerp(int32_t a, int32_t b, int32_t f)
{
	return a + (((b - a) * f) >> 16);
}

// One octave of value noise at block (x, z), cells of 1 << shift blocks.
inline int32_t octave(uint32_t key, int32_t x, int32_t z, int shift)
{
	x += offsetX(key);
	z += offsetZ(key);
	const int32_t mask = (1 << shift) - 1;
	const int32_t ix = x >> shift, iz = z >> shift;
	const int32_t fx = fade(((x & mask) << 8) >> shift), fz = fade(((z & mask) << 8) >> shift);
	const int32_t a = lerp(corner(key, ix, iz), corner(key, ix + 1, iz), fx);
	const int32_t b = lerp(corner(key, ix, iz + 1), corner(key, ix + 1, iz + 1), fx);
	return lerp(a, b, fz);
}

// The same octave at the 5 x 5 points (x0 + step * i, z0 + step * j), with the
// corners shared (the points span at most two cells: 4 * step <= 1 << shift),
// added >> weight into out[i][j]. Bit for bit octave()'s values.
DSI_BREEZE_ARM inline void octavePatch(uint32_t key, int32_t x0, int32_t z0, int32_t step, int shift, int weight, int32_t (&out)[5][5])
{
	x0 += offsetX(key);
	z0 += offsetZ(key);
	const int32_t mask = (1 << shift) - 1;
	const int32_t cx0 = x0 >> shift, cz0 = z0 >> shift;
	int32_t ci[5], fx[5], cj[5], fz[5];
	for (int32_t i = 0; i < 5; ++i)
	{
		const int32_t x = x0 + step * i, z = z0 + step * i;
		ci[i] = (x >> shift) - cx0;
		fx[i] = fade(((x & mask) << 8) >> shift);
		cj[i] = (z >> shift) - cz0;
		fz[i] = fade(((z & mask) << 8) >> shift);
	}
	int32_t v[3][3];
	const int32_t lastB = cj[4] + 1;
	for (int32_t a = 0; a <= ci[4] + 1; ++a)
		for (int32_t b = 0; b <= lastB; ++b)
			v[a][b] = corner(key, cx0 + a, cz0 + b);
	for (int32_t i = 0; i < 5; ++i)
	{
		// Along x first, once per row of corners: what octave() works out
		// for each of the point's two rows.
		const int32_t a = ci[i];
		int32_t p[3];
		for (int32_t b = 0; b <= lastB; ++b)
			p[b] = lerp(v[a][b], v[a + 1][b], fx[i]);
		for (int32_t j = 0; j < 5; ++j)
			out[i][j] += lerp(p[cj[j]], p[cj[j] + 1], fz[j]) >> weight;
	}
}

// Climate in 16.16 "unit" values: about 0..1, 0.5 the mean.
struct Climate
{
	int32_t continent, temperature, humidity;
};

// unit = 0.5 + v * gain / 65536 (v = -6144..6143): how far the fields reach into
// the table, i.e. how often the rarer biomes come.
constexpr int32_t kContinentGain = 8;
constexpr int32_t kClimateGain = 12;

// At a grid point (block coordinates, multiples of 8).
DSI_BREEZE_SMALL inline Climate climateAt(const Keys &k, int32_t x, int32_t z)
{
	Climate c;
	c.continent = 32768 + (octave(k.continent[0], x, z, 10) + (octave(k.continent[1], x, z, 9) >> 1)) * kContinentGain;
	c.temperature = 32768 + (octave(k.temperature[0], x, z, 8) + (octave(k.temperature[1], x, z, 7) >> 1)) * kClimateGain;
	c.humidity = 32768 + (octave(k.humidity[0], x, z, 8) + (octave(k.humidity[1], x, z, 7) >> 1)) * kClimateGain;
	return c;
}

inline Climate mean(const Climate &a, const Climate &b)
{
	return Climate{(a.continent + b.continent) >> 1, (a.temperature + b.temperature) >> 1, (a.humidity + b.humidity) >> 1};
}

// WorldChunkManagerFast.cpp's table, in 16.16.
inline uint32_t classify(const Climate &c)
{
	constexpr int32_t t018 = 11796, t030 = 19661, t038 = 24904, t040 = 26214, t042 = 27525, t045 = 29491,
		t055 = 36045, t062 = 40632, t075 = 49152, t080 = 52429, t082 = 53740;
	const int32_t temperature = c.temperature, humidity = c.humidity;
	if (c.continent < t042)
	{
		if (c.continent < t038 && temperature > t045 && temperature < t055 && humidity > t045 && humidity < t055)
			return kMushroom;
		return kOcean;
	}
	if (temperature < t018)
		return humidity > t055 ? kTaiga : kIcePlains;
	if (temperature < t038)
		return humidity > t055 ? kTaiga : kHills;
	if (temperature < t062)
	{
		if (humidity > t080)
			return kSwamp;
		return humidity > t045 ? kForest : kPlains;
	}
	if (temperature < t082)
	{
		if (humidity > t075)
			return kJungle;
		return humidity > t040 ? kForest : kPlains;
	}
	if (humidity < t030)
		return kDesert;
	return humidity > t075 ? kJungle : kPlains;
}

// BiomeGenBase's height range of the ten biomes, 16.16: {minHeight, maxHeight}.
struct Shape
{
	int32_t base, variation;
};

inline Shape shapeOf(uint32_t biome)
{
	switch (biome)
	{
	case kOcean: return Shape{-65536, 26214};    // -1.0, 0.4
	case kDesert: return Shape{6554, 13107};     // 0.1, 0.2
	case kHills: return Shape{13107, 85197};     // 0.2, 1.3
	case kTaiga: return Shape{6554, 26214};      // 0.1, 0.4
	case kSwamp: return Shape{-13107, 6554};     // -0.2, 0.1
	case kMushroom: return Shape{13107, 65536};  // 0.2, 1.0
	case kJungle: return Shape{13107, 26214};    // 0.2, 0.4
	default: return Shape{6554, 19661};          // 0.1, 0.3: plains, forest, ice plains
	}
}

inline bool cold(uint32_t biome)
{
	return biome == kTaiga || biome == kIcePlains;
}

// The climate at a lattice point (lx, lz: multiples of 4) from the grid: `grid(x, z)`
// gives it at multiples of 8. The generator and the queries both come here.
template <class Grid>
inline Climate latticeClimate(Grid &&grid, int32_t lx, int32_t lz)
{
	const bool midX = (lx & 4) != 0, midZ = (lz & 4) != 0;
	const int32_t x0 = lx & ~7, z0 = lz & ~7;
	Climate a = grid(x0, z0);
	if (midX)
		a = mean(a, grid(x0 + 8, z0));
	if (!midZ)
		return a;
	Climate b = grid(x0, z0 + 8);
	if (midX)
		b = mean(b, grid(x0 + 8, z0 + 8));
	return mean(a, b);
}

// Which of its chunk's lattice points (0..4 from the chunk's corner, both axes)
// column (x, z) takes its biome from: its own cell's corner or the next, by its hash.
inline int32_t pickX(uint32_t bits, int32_t localX) { return (localX + static_cast<int32_t>((bits >> 28) & 3)) >> 2; }
inline int32_t pickZ(uint32_t bits, int32_t localZ) { return (localZ + static_cast<int32_t>(bits >> 30)) >> 2; }

// The surface height in 16.16 from a smoothed shape and the noise sum n
// (-7680..7679 for the four octaves at 1, 1/2, 1/4, 1/8): 64 + base * 16
// (-18..+24 blocks) + 24 * relief * n / 4096, relief = variation * 0.75 + 0.15
// (0.15..1.15; * 0.5625 under the sea) -- the range of the earlier generator.
inline int32_t surfaceQ16(const Shape &s, int32_t noise)
{
	int32_t offset = s.base * 16;
	if (offset < -18 * 65536)
		offset = -18 * 65536;
	if (offset > 24 * 65536)
		offset = 24 * 65536;
	int32_t relief = ((s.variation * 3) >> 2) + 9830; // 16.16
	if (relief < 9830)
		relief = 9830;
	if (relief > 75366)
		relief = 75366;
	if (s.base < 0)
		relief = (relief * 9) >> 4;
	const int32_t amplitude8 = (24 * relief) >> 8; // 24 * relief in 8.8, below 7100
	return 64 * 65536 + offset + ((amplitude8 * noise) >> 4);
}

// A chunk at its 5 x 5 lattice points [x / 4][z / 4]: the biome, the surface
// height (16.16, 1.0 .. 120.99: the columns between stay in 1..120) and the fine
// noise (the two finest octaves, -6144..6143). Column (x, z) takes its biome from
// lattice[pickX(bits, x)][pickZ(bits, z)], bits = columnHash(): columnBiome().
struct ChunkPlan
{
	uint8_t lattice[5][5];
	int32_t height[5][5];
	int32_t detail[5][5];
};

inline Shape half(const Shape &a, const Shape &b)
{
	return Shape{(a.base + b.base) >> 1, (a.variation + b.variation) >> 1};
}

DSI_BREEZE_ARM inline void planChunk(const Keys &k, int32_t chunkX, int32_t chunkZ, ChunkPlan &plan)
{
	const int32_t x0 = chunkX * 16, z0 = chunkZ * 16;
	// Grid points -8 .. +24 from the corner: the chunk's 3 x 3 and a ring round them.
	int32_t continent[5][5] = {}, temperature[5][5] = {}, humidity[5][5] = {};
	octavePatch(k.continent[0], x0 - 8, z0 - 8, 8, 10, 0, continent);
	octavePatch(k.continent[1], x0 - 8, z0 - 8, 8, 9, 1, continent);
	octavePatch(k.temperature[0], x0 - 8, z0 - 8, 8, 8, 0, temperature);
	octavePatch(k.temperature[1], x0 - 8, z0 - 8, 8, 7, 1, temperature);
	octavePatch(k.humidity[0], x0 - 8, z0 - 8, 8, 8, 0, humidity);
	octavePatch(k.humidity[1], x0 - 8, z0 - 8, 8, 7, 1, humidity);
	Climate grid[5][5];
	Shape shape[5][5];
	for (int32_t i = 0; i < 5; ++i)
		for (int32_t j = 0; j < 5; ++j)
		{
			grid[i][j] = Climate{32768 + continent[i][j] * kContinentGain, 32768 + temperature[i][j] * kClimateGain,
				32768 + humidity[i][j] * kClimateGain};
			shape[i][j] = shapeOf(classify(grid[i][j]));
		}
	Shape smooth[3][3];
	for (int32_t i = 0; i < 3; ++i)
		for (int32_t j = 0; j < 3; ++j)
		{
			int32_t base = 0, variation = 0;
			for (int32_t a = 0; a < 3; ++a)
				for (int32_t b = 0; b < 3; ++b)
				{
					const int32_t w = (a == 1 ? 2 : 1) * (b == 1 ? 2 : 1);
					base += shape[i + a][j + b].base * w;
					variation += shape[i + a][j + b].variation * w;
				}
			smooth[i][j] = Shape{base >> 4, variation >> 4};
		}

	int32_t coarse[5][5] = {};
	for (int32_t i = 0; i < 5; ++i)
		for (int32_t j = 0; j < 5; ++j)
			plan.detail[i][j] = 0;
	octavePatch(k.height[0], x0, z0, 4, 7, 0, coarse);
	octavePatch(k.height[1], x0, z0, 4, 6, 1, coarse);
	octavePatch(k.height[2], x0, z0, 4, 5, 0, plan.detail);
	octavePatch(k.height[3], x0, z0, 4, 4, 1, plan.detail);

	auto at = [&grid, x0, z0](int32_t gx, int32_t gz) -> const Climate & {
		return grid[((gx - x0) >> 3) + 1][((gz - z0) >> 3) + 1];
	};
	for (int32_t a = 0; a < 5; ++a)
		for (int32_t b = 0; b < 5; ++b)
		{
			plan.lattice[a][b] = static_cast<uint8_t>(classify(latticeClimate(at, x0 + 4 * a, z0 + 4 * b)));
			// The shape between grid points: their mean, as the climate.
			const int32_t i = a >> 1, j = b >> 1;
			Shape s = smooth[i][j];
			if (a & 1)
				s = half(s, smooth[i + 1][j]);
			if (b & 1)
				s = half(s, (a & 1) ? half(smooth[i][j + 1], smooth[i + 1][j + 1]) : smooth[i][j + 1]);
			// The fine octaves weigh 1/4 and 1/8 in the height.
			int32_t height = surfaceQ16(s, coarse[a][b] + (plan.detail[a][b] >> 2));
			if (height < 65536)
				height = 65536;
			if (height > 121 * 65536 - 1)
				height = 121 * 65536 - 1;
			plan.height[a][b] = height;
		}
}

// The biomes of the lattice points (4 * (lx0 + i), 4 * (lz0 + j)), i < w, j < h,
// into out[j * w + i]. `grid` holds gridCount(lx0, lz0, w, h) entries.
// Grid points l0 / 2 .. (l0 + n - 1 + 1) / 2: an odd lattice index needs the
// grid point after it too.
inline int32_t gridSpan(int32_t l0, int32_t n)
{
	return ((l0 + n) >> 1) - (l0 >> 1) + 1;
}

inline int32_t gridCount(int32_t lx0, int32_t lz0, int32_t w, int32_t h)
{
	return gridSpan(lx0, w) * gridSpan(lz0, h);
}

DSI_BREEZE_SMALL inline void latticeBiomes(const Keys &k, int32_t lx0, int32_t lz0, int32_t w, int32_t h, Climate *grid, uint8_t *out)
{
	const int32_t gx0 = lx0 >> 1, gz0 = lz0 >> 1;
	const int32_t gw = gridSpan(lx0, w), gh = gridSpan(lz0, h);
	for (int32_t j = 0; j < gh; ++j)
		for (int32_t i = 0; i < gw; ++i)
			grid[j * gw + i] = climateAt(k, (gx0 + i) * 8, (gz0 + j) * 8);
	auto at = [grid, gx0, gz0, gw](int32_t x, int32_t z) -> const Climate & {
		return grid[((z >> 3) - gz0) * gw + (x >> 3) - gx0];
	};
	for (int32_t j = 0; j < h; ++j)
		for (int32_t i = 0; i < w; ++i)
			out[j * w + i] = static_cast<uint8_t>(classify(latticeClimate(at, (lx0 + i) * 4, (lz0 + j) * 4)));
}

// The biome of column (x, z) from the lattice biomes of latticeBiomes(lx0, lz0, w, ...)
// (a range holding the lattice points of the column's chunk next to it).
inline uint32_t columnBiome(const Keys &k, int32_t x, int32_t z, const uint8_t *lattice, int32_t lx0, int32_t lz0, int32_t w)
{
	const uint32_t bits = columnHash(k.column, x, z);
	const int32_t lx = ((x & ~15) >> 2) + pickX(bits, x & 15), lz = ((z & ~15) >> 2) + pickZ(bits, z & 15);
	return lattice[(lz - lz0) * w + lx - lx0];
}

} // namespace DsiBreeze
