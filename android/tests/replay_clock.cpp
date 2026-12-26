// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_main_clock.hpp"
#include <cstdlib>
using bf::AiPerformanceCounter;

// Production uses the actual monotonic time budget. A reproducibility run
// can advance the test process's AI budget clock once per query instead.
// All elapsed/CPU metrics below always come from native system clocks.
AiPerformanceCounter systemAiCounter() asm("__real__ZN2bf26nativeAiPerformanceCounterEv");
AiPerformanceCounter benchmarkAiCounter() asm("__wrap__ZN2bf26nativeAiPerformanceCounterEv");
AiPerformanceCounter benchmarkAiCounter(){
    if(!getenv("OB42_REPLAY_CLOCK"))return systemAiCounter();
    return {[ticks=uint64_t{0}]()mutable{return ++ticks;},[]{return uint64_t(1000000);}};
}
