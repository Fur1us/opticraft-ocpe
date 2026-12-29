#pragma once

#include <cstdint>
#include "java/Type.h"

#if PLATFORM_PSP
// Portable C++ implementation of the DS/DSi Breeze ("Brisa") integer overworld
// terrain generator. Writes all 32,768 bytes of `blocks`, 256 `biomeIds`
// (indexed z * 16 + x), and 256 `columnTop` entries (indexed x * 16 + z).
void pspBreezeTerrain(int64_t seed, int_t chunkX, int_t chunkZ,
                      byte_t *blocks, byte_t biomeIds[256], byte_t columnTop[256]);
#endif
