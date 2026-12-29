#ifdef PSP_PLATFORM

#include <kubridge.h>
#include <pspkernel.h>
#include <string.h>
#include <me-mist/me-mist-kcall.h>

/* Override libme-mist's kcall.prx deferred stubs (0x40090000) with direct
 * kuKernelCall() from libpspkubridge.a so kernel calls actually execute inside
 * a relocatable BUILD_PRX homebrew on PSP CFW without writing kcall.prx. */

int kCall_2(FCall const f, const unsigned int seg)
{
    struct KernelCallArg args;
    memset(&args, 0, sizeof(args));
    const unsigned int addr = seg | (unsigned int)f;
    sceKernelIcacheInvalidateAll();
    const int rc = kuKernelCall((void*)addr, &args);
    if (rc < 0)
        return rc;
    return (int)args.ret1;
}

int kCall_3(FPCall const f, const unsigned int seg, void* const param)
{
    struct KernelCallArg args;
    memset(&args, 0, sizeof(args));
    args.arg1 = (unsigned int)param;
    const unsigned int addr = seg | (unsigned int)f;
    sceKernelIcacheInvalidateAll();
    const int rc = kuKernelCall((void*)addr, &args);
    if (rc < 0)
        return rc;
    return (int)args.ret1;
}

int meMistCall(FPCall const call, void* const param)
{
    return kCall_3(call, 0x80000000u, param);
}

#endif /* PSP_PLATFORM */
