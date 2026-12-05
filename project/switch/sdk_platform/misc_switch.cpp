// Small pieces of the reXglue runtime for the Nintendo Switch (WORK_LOG 166): what newlib lacks
// (timegm), and the parts of seh_posix.cpp / exception_handler_posix.cpp that need signals, which
// Horizon does not have. Without them a real fault in game code simply crashes (Atmosphere shows
// its crash screen and writes a report) - fine until there is a reason to catch faults.
// Also: pread/pwrite/creat, host fibers (thread markers only), and the display cvars that the PC
// build defines in its window code.
#include <rex/cvar.h>
#include <rex/exception_handler.h>
#include <rex/logging.h>
#include <rex/platform/exceptions.h>
#include <rex/thread/fiber.h>

#include <fcntl.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <mutex>

extern "C" time_t timegm(struct tm* tm) {
  // Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's days_from_civil).
  int y = tm->tm_year + 1900, m = tm->tm_mon + 1, d = tm->tm_mday;
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = unsigned(y - era * 400);
  const unsigned doy = unsigned((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const long long days = (long long)era * 146097 + (long long)doe - 719468;
  return time_t(days * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec);
}

namespace rex::platform {

static thread_local SehThreadState tls_seh_state;
static thread_local bool tls_seh_active = false;

SehThreadState& seh_thread_state() { return tls_seh_state; }
int seh_filter(uint32_t, void*) { return 0; }
[[noreturn]] void seh_rethrow() { std::abort(); }
void seh_initialize() { g_seh_initialized.exchange(true); }
bool& seh_active() { return tls_seh_active; }

}  // namespace rex::platform

namespace rex::arch {

void ExceptionHandler::Install(Handler fn, void* data) {
  (void)fn;
  (void)data;
}
void ExceptionHandler::Uninstall(Handler fn, void* data) {
  (void)fn;
  (void)data;
}

}  // namespace rex::arch

// ---- positioned file access (newlib declares pread/pwrite/creat, libnx does not provide them) ----
// Seek, transfer, seek back - under one lock, so reads from several threads never mix up their
// positions (the runtime's file handles only ever use these calls).
namespace {
std::mutex g_positioned_io_mutex;
}
extern "C" ssize_t pread(int fd, void* buf, size_t count, off_t offset) {
  std::lock_guard<std::mutex> lock(g_positioned_io_mutex);
  off_t old = lseek(fd, 0, SEEK_CUR);
  if (old < 0 || lseek(fd, offset, SEEK_SET) < 0) return -1;
  ssize_t done = read(fd, buf, count);
  lseek(fd, old, SEEK_SET);
  return done;
}
extern "C" ssize_t pwrite(int fd, const void* buf, size_t count, off_t offset) {
  std::lock_guard<std::mutex> lock(g_positioned_io_mutex);
  off_t old = lseek(fd, 0, SEEK_CUR);
  if (old < 0 || lseek(fd, offset, SEEK_SET) < 0) return -1;
  ssize_t done = write(fd, buf, count);
  lseek(fd, old, SEEK_SET);
  return done;
}
extern "C" int creat(const char* path, mode_t mode) { return open(path, O_WRONLY | O_CREAT | O_TRUNC, mode); }

// ---- host fibers ----
// Every guest thread turns itself into a fiber when it starts (xthread.cpp); only games that use
// the 360's own fibers ever switch between them, and Spyro does not. So a thread fiber is just a
// marker here, and creating or switching to another fiber is reported and refused.
namespace rex::thread {
thread_local Fiber* Fiber::tls_current_ = nullptr;
Fiber* Fiber::ConvertCurrentThread() {
  tls_current_ = new Fiber();
  return tls_current_;
}
Fiber* Fiber::Create(size_t stack_size, void (*entry)(void*), void* arg) {
  (void)stack_size;
  (void)entry;
  (void)arg;
  REXLOG_ERROR("[switch] the game wants a fiber - not supported on the Switch yet");
  return nullptr;
}
void Fiber::SwitchTo(Fiber* target) {
  (void)target;
  REXLOG_ERROR("[switch] the game switches fibers - not supported on the Switch yet");
  std::abort();
}
void Fiber::Destroy() {
  if (tls_current_ == this) tls_current_ = nullptr;
  delete this;
}
}  // namespace rex::thread

// ---- display settings the runtime reads (the PC build defines them with its window code) ----
REXCVAR_DEFINE_INT32(window_width, 0, "UI/Window", "Window width (unused on the Switch)");
REXCVAR_DEFINE_INT32(window_height, 0, "UI/Window", "Window height (unused on the Switch)");
REXCVAR_DEFINE_INT32(video_mode_width, 1280, "Display", "Guest video mode width in pixels");
REXCVAR_DEFINE_INT32(video_mode_height, 720, "Display", "Guest video mode height in pixels");
REXCVAR_DEFINE_STRING(resolution, "", "Display", "Resolution preset (unused on the Switch)");
REXCVAR_DEFINE_DOUBLE(video_mode_refresh_rate, 60.0, "Display", "Guest video mode refresh rate in Hz");
