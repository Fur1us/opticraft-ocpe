#include "platform/Diagnostics.h"

#ifdef PSP_PLATFORM

#include "psp/system/PspBootstrap.h"

const char* platformOomDiagnosticLine(int index)
{
    (void)index;
    return "";
}

void platformMemoryCheckpoint(const char* tag)
{
    (void)tag;
}

void platformHardwareCheckpoint(const char* tag)
{
    (void)tag;
}

long platformHeapFreeKb()
{
    return static_cast<long>(PspBootstrap::freeHeapKb());
}

void platformCaptureBadAlloc()
{
}

#endif // PSP_PLATFORM
