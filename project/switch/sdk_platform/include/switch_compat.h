// Forced into every file of the Switch build (WORK_LOG 166): what newlib lacks that the SDK uses.
#pragma once
#ifdef __SWITCH__
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
time_t timegm(struct tm* tm);  // project\switch\sdk_platform\misc_switch.cpp
#ifdef __cplusplus
}
#endif
#ifndef CLOCK_MONOTONIC_RAW
#define CLOCK_MONOTONIC_RAW CLOCK_MONOTONIC
#endif
#endif
