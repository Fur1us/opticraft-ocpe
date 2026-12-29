#pragma once

#include <cstddef>

// Ported from Samuel-DS-DSi-Port:
// dynamic_cast<To *>(p) remembered by p's vtable pointer, for casts made
// every frame or every chunk lookup on the same few objects.
template <class To>
struct CastMemo
{
	const void *vptr;
	std::ptrdiff_t delta;
	bool ok;

	template <class From>
	To *cast(From *p)
	{
		if (p == nullptr)
			return nullptr;
		typedef const void *__attribute__((may_alias)) VtablePtr;
		const void *const v = *reinterpret_cast<const VtablePtr *>(p);
		if (v != vptr)
		{
			To *const r = dynamic_cast<To *>(p);
			ok = r != nullptr;
			delta = ok ? reinterpret_cast<const char *>(r) - reinterpret_cast<const char *>(p) : 0;
			vptr = v;
			return r;
		}
		return ok ? reinterpret_cast<To *>(reinterpret_cast<char *>(p) + delta) : nullptr;
	}
};

#define CAST_MEMO(To, p) ([](auto *castMemoSource) -> To * { \
	static CastMemo<To> castMemo{}; \
	return castMemo.cast(castMemoSource); }(p))
