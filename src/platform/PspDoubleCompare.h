#pragma once

#include <cstdint>
#include <cstring>

// Ported from Samuel-DS-DSi-Port/src/dsi/math/DsiDoubleCompare.h.
// PSP's Allegrex FPU is single-precision only, so `double` comparisons call
// soft-float libgcc helpers (__ltdf2/__ledf2/__gtdf2/__gedf2). For non-NaN
// values the 64-bit integer key below orders identically to IEEE-754 doubles
// (+0.0 and -0.0 share key 0).
namespace pspDouble
{
inline std::int64_t key(double d)
{
    std::int64_t bits;
    std::memcpy(&bits, &d, sizeof(bits));
    return bits >= 0 ? bits : -(bits & INT64_MAX);
}

inline bool lt(double a, double b) { return key(a) < key(b); }
inline bool le(double a, double b) { return key(a) <= key(b); }
inline bool gt(double a, double b) { return key(a) > key(b); }
inline bool ge(double a, double b) { return key(a) >= key(b); }
inline bool gtZero(double d) { return key(d) > 0; }
inline bool ltZero(double d) { return key(d) < 0; }
} // namespace pspDouble
