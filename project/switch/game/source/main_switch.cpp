// SpyroNX test build 14 - phase 3 of the Switch port (WORK_LOG 167): the recompiled game with
// graphics (our plume renderer on deko3d, plume_deko3d.cpp). A text screen only when the game can't
// start (missing files, too little memory); then the screen belongs to the renderer. The speed is still measured (frame rate, frame times, CPU clock,
// memory): every 5 s in the log, and in speed_report.txt.
//
// Folder on the SD card: sdmc:/switch/SpyroRecomp/ (wherever the .nro is)
//   SpyroNX.nro          this app; since test 14 the game's shaders for the Switch GPU are inside it
//                        (romfs:/spyro_shaders_nx.bin; a spyro_shaders_nx.bin next to it still works)
//   game/                the game's files (default.xex, Data/, ...): unpacked from the game's .iso on
//                        the PC by SpyroNX-Setup.exe (project\switch\setup, test 14), or copied
//   user/                saves etc. (made on the first run)
//   logs/                reXglue's log (spyronx_N.log); profile.txt (where the game's main thread
//                        spends its time in the level, test 9)
//   env.txt              optional test switches, one KEY=VALUE per line (SPYRO_AUTOBOOT is ignored
//                        since test 12)
//   recomp_settings.ini  the game's Recomp Settings (written on the first run)
//   speed_report.txt     the results (rewritten every 30 s and on quit)
// Clocks: left as they are since test 12 (sys-clk's overclock profile; tests 9-11 forced 1020 MHz
// and fought it). Read and logged (CPU, GPU, memory); the stats are split normal / overclocked by
// the CPU clock measured. Buttons while it runs: Minus + ZR = CPU clock 1020 <-> 1785 MHz (set
// directly, not the system's boost mode, which also slows the GPU; a sys-clk profile undoes it);
// hold Minus + Plus = quit.
#include <switch.h>

#include <unistd.h>

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include <rex/chrono/clock.h>

#include "game_start.h"
#include "plume_renderer.h"
#include "switch_app.h"
#include "switch_stats.h"

namespace fs = std::filesystem;
using namespace spyro;

namespace spyro::switch_app {
namespace {
// Written "/switch/..." without the "sdmc:" device in front: libnx finds it on the SD card (the
// default device), and the C++ library only counts a path that starts with "/" as absolute -
// std::filesystem::absolute("sdmc:/x") puts the current folder in front of it, and the runtime's
// VFS setup then threw on that path (test 2's first run, WORK_LOG 166).
fs::path g_home = "/switch/SpyroRecomp";
volatile bool g_quit = false;
}  // namespace

fs::path HomeDir() { return g_home; }
void RequestQuit() { g_quit = true; }
bool QuitRequested() { return g_quit; }

}  // namespace spyro::switch_app

namespace {

std::string Format(const char* fmt, ...) {
  char buf[512];
  va_list a;
  va_start(a, fmt);
  std::vsnprintf(buf, sizeof(buf), fmt, a);
  va_end(a);
  return buf;
}

u64 Info(u32 id) {
  u64 v = 0;
  svcGetInfo(&v, id, CUR_PROCESS_HANDLE, 0);
  return v;
}

// Test switches for our code (it reads them as environment variables, like the PC test runs).
void LoadEnvFile(const fs::path& path) {
  std::ifstream in(path);
  std::string line;
  while (std::getline(in, line)) {
    if (auto hash = line.find('#'); hash != std::string::npos) line.resize(hash);
    auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    auto trim = [](std::string s) {
      size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
      return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
    if (!key.empty()) setenv(key.c_str(), value.c_str(), 1);
  }
}

bool HasFileNoCase(const fs::path& dir, const std::string& name) {
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    std::string n = e.path().filename().string();
    if (n.size() != name.size()) continue;
    bool same = true;
    for (size_t i = 0; i < n.size() && same; ++i)
      same = std::tolower(static_cast<unsigned char>(n[i])) == std::tolower(static_cast<unsigned char>(name[i]));
    if (same) return true;
  }
  return false;
}

// A clock in MHz (clkrst on firmware 8+, pcv before): the CPU, the GPU (PcvModuleId_GPU /
// PcvModule_GPU) or the memory (PcvModuleId_EMC / PcvModule_EMC).
class CpuClock {
 public:
  explicit CpuClock(PcvModuleId id = PcvModuleId_CpuBus, PcvModule old_id = PcvModule_CpuBus) : old_id_(old_id) {
    if (hosversionAtLeast(8, 0, 0)) {
      clkrst_ = R_SUCCEEDED(clkrstInitialize()) && R_SUCCEEDED(clkrstOpenSession(&session_, id, 3));
    } else {
      pcv_ = R_SUCCEEDED(pcvInitialize());
    }
  }
  u32 Mhz() {
    u32 hz = 0;
    if (clkrst_) clkrstGetClockRate(&session_, &hz);
    else if (pcv_) pcvGetClockRate(old_id_, &hz);
    return hz / 1000000;
  }
  // Sets the CPU clock itself (WORK_LOG 167). The system's boost mode (appletSetCpuBoostMode) is
  // no use while drawing: it also drops the GPU to 76.8 MHz (WORK_LOG 166).
  Result SetMhz(u32 mhz) {
    if (clkrst_) return clkrstSetClockRate(&session_, mhz * 1000000);
    if (pcv_) return pcvSetClockRate(old_id_, mhz * 1000000);
    return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
  }

 private:
  PcvModule old_id_;
  bool clkrst_ = false, pcv_ = false;
  ClkrstSession session_{};
};

// Test 12 (WORK_LOG 167): above this the CPU counts as overclocked (sys-clk or Minus + ZR).
constexpr u32 kOverclockedMhz = 1100;

std::string Percent(uint64_t part, uint64_t whole) {
  return whole ? Format("%3.0f%%", 100.0 * double(part) / double(whole)) : std::string("  - ");
}

std::string TotalsLine(const char* label, const switch_stats::Totals& t) {
  if (!t.frames) return Format("%s no frames yet", label);
  return Format("%s %5.1f fps avg | 60+ %s  30-60 %s  20-30 %s  under 20 %s | slowest %.0f ms | %llu frames",
                label, t.seconds > 0 ? double(t.frames) / t.seconds : 0.0, Percent(t.fps60, t.frames).c_str(),
                Percent(t.fps30, t.frames).c_str(), Percent(t.fps20, t.frames).c_str(),
                Percent(t.slower, t.frames).c_str(), t.worst_ms, static_cast<unsigned long long>(t.frames));
}

struct State {
  bool started = false;
  std::string error;
  bool boost = false;   // the CPU clock measured above kOverclockedMhz
  bool raised = false;  // we set 1785 MHz (Minus + ZR): back to 1020 on quit
  bool seen_main_menu = false;
  bool in_level = false;
  int menu = -1;
  u32 cpu_mhz = 0, gpu_mhz = 0, mem_mhz = 0;
  double run_seconds = 0;
  switch_stats::Period last;
  double fps = 0;
};

void WriteReport(const State& s) {
  std::ofstream out(switch_app::HomeDir() / "speed_report.txt", std::ios::trunc);
  std::time_t now = std::time(nullptr);
  char when[64];
  std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
  out << "SpyroNX test build 14 (phase 3: graphics) - speed report\n"
      << "written " << when << ", running " << int(s.run_seconds / 60) << " min " << int(s.run_seconds) % 60
      << " s\n";
  out << "game status: " << (!s.started ? "did not start: " + s.error : s.in_level ? "in the level" : "menus / loading")
      << "\n";
  out << Format("last menu state 0x%02X, CPU %u MHz (%s), GPU %u MHz, memory %u MHz\n", s.menu & 0xFF, s.cpu_mhz,
                s.boost ? "overclocked" : "normal", s.gpu_mhz, s.mem_mhz);
  out << Format("memory used %llu MB of %llu MB\n", static_cast<unsigned long long>(Info(InfoType_UsedMemorySize) >> 20),
                static_cast<unsigned long long>(Info(InfoType_TotalMemorySize) >> 20));
  out << "\nIn the level (frames over 250 ms counted apart as pauses):\n";
  for (int b = 0; b < 2; ++b) {
    switch_stats::Totals t = switch_stats::GetTotals(b);
    out << TotalsLine(b ? "  CPU overclocked (over 1100 MHz): " : "  CPU normal (1100 MHz or less) : ", t) << "\n";
    if (t.frames || t.pauses)
      out << Format("                                   pauses over 250 ms: %llu\n",
                    static_cast<unsigned long long>(t.pauses));
  }
}

void DrawScreen(const State& s) {
  consoleClear();
  std::printf("SpyroNX test build 14 - Spyro: Dawn of the Dragon on Switch\n");
  std::printf("------------------------------------------------------------------------------\n\n");
  if (!s.started) {
    std::printf("The game did not start:\n  %s\n\nHold Minus + Plus to quit.\n", s.error.c_str());
    consoleUpdate(nullptr);
    return;
  }
  std::printf("Game        : %s\n", s.in_level ? "playing (in the level)" : "menus / loading / videos");
  std::printf("Menu state  : 0x%02X\n", s.menu & 0xFF);
  if (s.last.since_last_frame < 0)
    std::printf("Frame rate  : waiting for the first frame...\n");
  else if (s.last.since_last_frame > 2.0)
    std::printf("Frame rate  : no new frame for %.0f s (loading, or stuck)\n", s.last.since_last_frame);
  else
    std::printf("Frame rate  : %5.1f fps   (frame time %.1f ms on average, slowest %.1f ms)\n", s.fps, s.last.avg_ms,
                s.last.max_ms);
  std::printf("Draw calls  : %u per frame\n", s.last.draws);
  std::printf("CPU         : %u MHz (%s)\n", s.cpu_mhz, s.boost ? "overclocked" : "normal");
  std::printf("Memory used : %llu MB of %llu MB\n", static_cast<unsigned long long>(Info(InfoType_UsedMemorySize) >> 20),
              static_cast<unsigned long long>(Info(InfoType_TotalMemorySize) >> 20));
  std::printf("Running     : %d:%02d\n\n", int(s.run_seconds / 60), int(s.run_seconds) % 60);
  std::printf("In the level so far:\n");
  std::printf("%s\n", TotalsLine(" normal     :", switch_stats::GetTotals(0)).c_str());
  std::printf("%s\n\n", TotalsLine(" overclocked:", switch_stats::GetTotals(1)).c_str());
  std::printf("Your controller works in the game (as an Xbox 360 pad) - you can play blind.\n");
  std::printf("  Minus + ZR        : CPU clock 1020 <-> 1785 MHz (not while a sys-clk profile is on)\n");
  std::printf("  Hold Minus + Plus : quit (results in speed_report.txt)\n");
  consoleUpdate(nullptr);
}

// The shaders: inside the .nro since test 14 (romfs), or a spyro_shaders_nx.bin next to it.
bool HaveShaderPack(const fs::path& home) {
  if (FILE* f = std::fopen("romfs:/spyro_shaders_nx.bin", "rb")) {
    std::fclose(f);
    return true;
  }
  return HasFileNoCase(home, "spyro_shaders_nx.bin");
}

}  // namespace

// Any abort (libnx, deko3d - whose release library aborts without a message) first leaves its
// result code in the log, written to the card at once (link option --wrap=diagAbortWithResult,
// CMakeLists.txt). Test 3 died in deko3d with nothing in the log (WORK_LOG 167).
// The silent ways out leave a line too (link options --wrap=abort / --wrap=__assert_func): test 4
// ended with nothing in the log and no crash report - an abort, an uncaught C++ error or a failed
// check prints to the text console (not there any more) and drops back to the Homebrew Menu.
namespace {
volatile bool g_logging = false;     // the log exists (StartLogging ran)
volatile bool g_last_words = false;  // said already (a failed check then aborts: one line)
void LastWords(const std::string& line) {
  if (!g_logging || g_last_words) return;
  g_last_words = true;
  switch_app::Log(line);
  switch_app::FlushLog();
}
}  // namespace
extern "C" NX_NORETURN void __real_diagAbortWithResult(Result res);
extern "C" NX_NORETURN void __wrap_diagAbortWithResult(Result res) {
  LastWords(Format("[switch] ABORT: result 0x%X (module %u, description %u) - module 359 = deko3d", res, R_MODULE(res),
                   R_DESCRIPTION(res)));
  __real_diagAbortWithResult(res);
}
extern "C" NX_NORETURN void __real_abort(void);
extern "C" NX_NORETURN void __wrap_abort(void) {
  LastWords("[switch] ABORT: abort() was called");
  __real_abort();
}
extern "C" NX_NORETURN void __real___assert_func(const char* file, int line, const char* func, const char* expr);
extern "C" NX_NORETURN void __wrap___assert_func(const char* file, int line, const char* func, const char* expr) {
  LastWords(Format("[switch] ABORT: failed check \"%s\" in %s (%s line %d)", expr ? expr : "?", func ? func : "?",
                   file ? file : "?", line));
  __real___assert_func(file, line, func, expr);
}
namespace {
[[noreturn]] void OnTerminate() {
  std::string what = "std::terminate without an error";
  if (std::exception_ptr e = std::current_exception()) {
    try {
      std::rethrow_exception(e);
    } catch (const std::exception& x) {
      what = std::string("uncaught C++ error: ") + x.what();
    } catch (...) {
      what = "uncaught C++ error of an unknown kind";
    }
  }
  LastWords("[switch] ABORT: " + what);
  __real_abort();
}
}  // namespace

int main(int argc, char** argv) {
  // No text console unless there is an error to show: the console and deko3d share the default
  // window, and the console's teardown leaves it reset (format 0, disconnected) - test 3's
  // second frame then failed to get a screen image (WORK_LOG 167).
  bool console = false;
  auto show_console = [&console] {
    if (!console) consoleInit(nullptr);
    console = true;
  };
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  PadState pad;
  padInitializeDefault(&pad);
  romfsInit();  // the shaders are inside the .nro (test 14); without them HaveShaderPack says so

  // Home: the .nro's folder (argv[0] = "sdmc:/switch/.../spyronx.nro"), without the device name.
  if (argc > 0 && argv[0] && std::string(argv[0]).rfind("sdmc:/", 0) == 0)
    switch_app::g_home = fs::path(std::string(argv[0]).substr(5)).parent_path();
  fs::path home = switch_app::HomeDir();
  chdir(("sdmc:" + home.string()).c_str());  // recomp_settings.ini and friends are relative paths
  std::error_code ec;
  fs::create_directories(home / "logs", ec);
  fs::create_directories(home / "user", ec);
  LoadEnvFile(home / "env.txt");
  // Test 12 (WORK_LOG 167): the user starts the game with the controller now - the menu-walking test
  // bot (test_input.cpp) stays off even if an old env.txt still turns it on.
  const bool had_autoboot = std::getenv("SPYRO_AUTOBOOT") != nullptr;
  unsetenv("SPYRO_AUTOBOOT");

  State s;
  CpuClock clock, gpu_clock(PcvModuleId_GPU, PcvModule_GPU), mem_clock(PcvModuleId_EMC, PcvModule_EMC);
  const u64 total_mb = Info(InfoType_TotalMemorySize) >> 20;
  if (total_mb < 2048) {
    s.error = Format("only %llu MB of memory. Start it through a game: hold R while starting any game\n"
                     "  from the HOME menu, then pick SpyroNX in the Homebrew Menu.",
                     static_cast<unsigned long long>(total_mb));
  } else if (!HasFileNoCase(home / "game", "default.xex")) {
    s.error = "no game files in\n  " + (home / "game").string() +
              "\n  On your PC, drop the game's .iso on SpyroNX-Setup.exe and copy what it makes to the SD card.";
  } else if (!HaveShaderPack(home)) {
    s.error = "no shaders: this SpyroNX.nro was built without them inside - put spyro_shaders_nx.bin in\n  " +
              home.string();
  } else {
    switch_app::StartLogging(home / "logs");
    g_logging = true;
    std::set_terminate(OnTerminate);
    std::atexit([] { LastWords("[switch] the app ended through exit() (not the quit buttons)"); });
    // Error text the code prints (the C++ library's, before an abort) goes to logs/stderr.txt
    // instead of the missing text console; unbuffered, so it is on the card even if the app dies.
    if (FILE* f = std::freopen(("sdmc:" + (home / "logs" / "stderr.txt").string()).c_str(), "w", stderr))
      std::setvbuf(f, nullptr, _IONBF, 0);
    // Test 12 (WORK_LOG 167): the clocks are left as they are (tests 9-11 set 1020 MHz at the start
    // and every half second after - fighting sys-clk's overclock profile, 703 changes in one run).
    // Only read and logged; the stats are split by the clock measured.
    s.cpu_mhz = clock.Mhz();
    s.boost = s.cpu_mhz > kOverclockedMhz;
    switch_app::Log(Format("[switch] clocks at start: CPU %u MHz, GPU %u MHz, memory %u MHz (left as they are)",
                           s.cpu_mhz, gpu_clock.Mhz(), mem_clock.Mhz()));
    if (had_autoboot)
      switch_app::Log("[switch] env.txt has SPYRO_AUTOBOOT: ignored (the menu-walking test bot is off since test 12)");
    switch_stats::StartCoreMonitor();
    switch_app::Log(Format("[switch] game thread profiler: %s",
                           switch_stats::StartProfiler() ? "on (logs/profile.txt)" : "NOT available"));
    // The screen goes to the renderer (its swapchain is made at the game's first frame).
    plume_renderer::SetWindow(nwindowGetDefault());
    s.started = switch_app::StartGame(home / "game", home / "user", s.error);
    if (!s.started) plume_renderer::SetWindow(nullptr);
  }
  if (!s.started) show_console();  // the reason on the text screen

  u64 start_tick = armGetSystemTick();
  u64 last_screen = 0, last_report = 0, last_flush = 0, quit_held_since = 0;
  int log_every = 0;
  while (appletMainLoop() && !switch_app::QuitRequested()) {
    padUpdate(&pad);
    u64 held = padGetButtons(&pad), down = padGetButtonsDown(&pad);
    u64 now = armGetSystemTick();
    double t = armTicksToNs(now - start_tick) / 1e9;

    if ((held & HidNpadButton_Minus) && (down & HidNpadButton_ZR)) {
      // From the clock measured now (sys-clk may have changed it). A sys-clk profile for the game
      // puts its own clock back within a second.
      const u32 want = clock.Mhz() > kOverclockedMhz ? 1020 : 1785;
      Result rc = clock.SetMhz(want);
      s.raised = want > kOverclockedMhz && R_SUCCEEDED(rc);
      s.cpu_mhz = clock.Mhz();
      s.boost = s.cpu_mhz > kOverclockedMhz;
      switch_app::Log(Format("[switch] CPU clock %u MHz (Minus + ZR): %s (result 0x%X), now %u MHz", want,
                             R_SUCCEEDED(rc) ? "set" : "FAILED", rc, s.cpu_mhz));
    }
    if ((held & HidNpadButton_Minus) && (held & HidNpadButton_Plus)) {
      if (!quit_held_since) quit_held_since = now;
      if (armTicksToNs(now - quit_held_since) > 1000000000ull) break;
    } else {
      quit_held_since = 0;
    }

    if (armTicksToNs(now - last_screen) >= 500000000ull) {
      last_screen = now;
      s.run_seconds = t;
      // Test 12: read only - the clock is sys-clk's (or the system's) to set; changes are logged.
      const u32 prev_mhz = s.cpu_mhz;
      s.cpu_mhz = clock.Mhz();
      s.boost = s.cpu_mhz > kOverclockedMhz;
      if (s.started && prev_mhz && (s.cpu_mhz + 50 < prev_mhz || s.cpu_mhz > prev_mhz + 50)) {
        static int s_changes = 0;
        if (s_changes++ < 20)
          switch_app::Log(Format("[switch] CPU clock changed: %u -> %u MHz (GPU %u MHz, memory %u MHz)", prev_mhz,
                                 s.cpu_mhz, gpu_clock.Mhz(), mem_clock.Mhz()));
      }
      if (s.started) {
        s.menu = switch_app::MenuState();
        s.seen_main_menu |= s.menu == 0x09;
        // Menu 0x24 is also the loading screen (5-18 draws a frame; a level has 200+): WORK_LOG 166.
        s.in_level = s.seen_main_menu && s.menu == 0x24 && s.last.draws > 100;
        switch_stats::SetBucket(s.in_level ? (s.boost ? 1 : 0) : -1);
        switch_stats::SetOverclocked(s.boost);
        s.last = switch_stats::Take();
        s.fps = s.last.seconds > 0 ? s.last.frames / s.last.seconds : 0;
        if (++log_every % 10 == 0) {  // every 5 s
          // Test 7: the presenting thread's own CPU time per frame and its core, and how busy each
          // core was over the 5 s (where the frame time goes, WORK_LOG 167).
          int busy[3];
          switch_stats::CoreBusy(busy);
          // Test 8: guest seconds per real second (1.00 = right; test 7's clock ran 52x fast).
          static u64 s_guest0 = 0, s_real0 = 0;
          const u64 guest = rex::chrono::Clock::QueryGuestTickCount(), real = armGetSystemTick();
          double guest_rate = 0;
          if (s_real0 && real > s_real0)
            guest_rate = (double(guest - s_guest0) / double(rex::chrono::Clock::guest_tick_frequency())) /
                         (double(armTicksToNs(real - s_real0)) / 1e9);
          s_guest0 = guest;
          s_real0 = real;
          switch_app::Log(Format("[switch] %.1f fps, avg %.1f ms, max %.1f ms, menu 0x%02X, CPU %u MHz, %u draws, "
                                 "%llu MB used | game thread %.1f ms CPU a frame (core %d), cores busy %d/%d/%d %%, "
                                 "guest clock x%.2f | GPU %u MHz, memory %u MHz | movie pictures %.1f a second",
                                 s.fps, s.last.avg_ms, s.last.max_ms, s.menu & 0xFF, s.cpu_mhz, s.last.draws,
                                 static_cast<unsigned long long>(Info(InfoType_UsedMemorySize) >> 20), s.last.cpu_ms,
                                 s.last.core, busy[0], busy[1], busy[2], guest_rate, s.gpu_mhz = gpu_clock.Mhz(),
                                 s.mem_mhz = mem_clock.Mhz(),
                                 s.last.seconds > 0 ? s.last.video_frames / s.last.seconds : 0.0));
        }
      }
      if (!s.started) DrawScreen(s);  // in the game the screen is the renderer's
    }
    if (armTicksToNs(now - last_report) >= 30000000000ull) {
      last_report = now;
      WriteReport(s);
      if (s.started) switch_stats::WriteProfile((home / "logs" / "profile.txt").c_str(), (home / "logs" / "profile_video.txt").c_str());
    }
    if (s.started && armTicksToNs(now - last_flush) >= 2000000000ull) {
      last_flush = now;
      switch_app::FlushLog();
    }
    svcSleepThread(50000000ll);  // 20 times a second
  }

  // Quit: results and log on the card, then end the process at once (the game's threads are still
  // running; a normal return would tear down memory under them). Back to the HOME menu.
  WriteReport(s);
  if (s.started) {
    switch_stats::WriteProfile((home / "logs" / "profile.txt").c_str(), (home / "logs" / "profile_video.txt").c_str());
    switch_app::Log("[switch] quit");
    switch_app::FlushLog();
  }
  if (s.raised) clock.SetMhz(1020);  // we raised it (Minus + ZR): back to normal for the HOME menu
  if (console) consoleExit(nullptr);
  svcExitProcess();
}
