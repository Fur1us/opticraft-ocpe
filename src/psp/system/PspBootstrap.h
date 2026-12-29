#pragma once

#ifdef PSP_PLATFORM

namespace PspBootstrap
{
    void init();
    void shutdown();
    bool isRunning();
    bool isSuspended();
    void pollSystemEvents();
    void setCpuClock(int cpuMhz, int busMhz);
    bool isSlimRam();
    int freeHeapKb();
}

#endif // PSP_PLATFORM
