// Stand-in for FFmpeg's libavutil/log.h on the Switch (WORK_LOG 166): the SDK's XMA decoder only
// hands FFmpeg a log callback. FFmpeg itself is not built for the Switch yet (phase 4); the callback
// setter is a no-op in project\switch\sdk_platform\audio_switch.cpp.
#pragma once
#include <stdarg.h>

#define AV_LOG_QUIET -8
#define AV_LOG_PANIC 0
#define AV_LOG_FATAL 8
#define AV_LOG_ERROR 16
#define AV_LOG_WARNING 24
#define AV_LOG_INFO 32
#define AV_LOG_VERBOSE 40
#define AV_LOG_DEBUG 48
#define AV_LOG_TRACE 56

void av_log_set_callback(void (*callback)(void*, int, const char*, va_list));
