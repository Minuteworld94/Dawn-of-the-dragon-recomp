// Starts the recompiled game on the Switch (WORK_LOG 166): the steps reXglue's ReXApp takes on PC
// (rex_app.cpp SetupEnvironment / ConstructRuntime / LaunchModule), without a window - logging,
// the runtime with our Switch audio and controller layers, the game's settings (plume mode: no GPU
// emulation), default.xex, and the game's main thread. Kept apart from main_switch.cpp so the
// generated headers and libnx's never meet in one file.
#include "game_start.h"

#include <rex/audio/audio_system.h>
#include <rex/cvar.h>
#include <rex/input/input_system.h>
#include <rex/kernel/crt/heap.h>
#include <rex/kernel/init.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xthread.h>

#include <fmt/format.h>

#include "spyrodotd_init.h"
#include "spyro_controls.h"
#include "spyro_settings.h"

namespace rex::audio {
std::unique_ptr<AudioSystem> CreateSwitchAudioSystem(runtime::FunctionDispatcher* function_dispatcher);
}  // namespace rex::audio

namespace spyro::switch_app {
namespace {
rex::Runtime* g_runtime = nullptr;                          // lives until the process ends
rex::system::object_ref<rex::system::XThread> g_main_thread;  // the game's main thread
}  // namespace

void StartLogging(const std::filesystem::path& log_dir) {
  rex::LogConfig config = rex::BuildLogConfig("info", {});
  config.app_name = "spyronx";
  config.log_dir = log_dir;
  config.dir_budget_bytes = 32ull << 20;  // keep the newest logs, at most 32 MB
  config.log_to_console = false;          // the screen is the speed display
  config.flush_level = spdlog::level::warn;  // the SD card is slow: the main loop flushes regularly
  rex::InitLogging(config);
}

namespace {
bool StartGameSteps(const std::filesystem::path& game_dir, const std::filesystem::path& user_dir, std::string& error);
}

// A C++ exception during setup (e.g. std::filesystem on a path it does not like) becomes a message
// on the screen and in the log instead of an instant crash.
bool StartGame(const std::filesystem::path& game_dir, const std::filesystem::path& user_dir, std::string& error) {
  try {
    return StartGameSteps(game_dir, user_dir, error);
  } catch (const std::exception& e) {
    error = fmt::format("setup failed: {}", e.what());
  } catch (...) {
    error = "setup failed (unknown error)";
  }
  REXLOG_ERROR("[switch] {}", error);
  rex::FlushLogging();
  return false;
}

namespace {
bool StartGameSteps(const std::filesystem::path& game_dir, const std::filesystem::path& user_dir, std::string& error) {
  REXLOG_INFO("[switch] starting: game {} user {}", game_dir.string(), user_dir.string());
  g_runtime = new rex::Runtime(game_dir, user_dir, {}, user_dir / "cache", {});

  rex::RuntimeConfig config;
  config.kernel_init = rex::kernel::InitializeKernel;
  config.input_factory = REX_INPUT_BACKEND(rex::input::CreateDefaultInputSystem);
  config.audio_factory = [](rex::runtime::FunctionDispatcher* fd) -> std::unique_ptr<rex::system::IAudioSystem> {
    return rex::audio::CreateSwitchAudioSystem(fd);
  };
  spyro::OnPreSetup(config);  // recomp_settings.ini; plume mode (no GPU emulation)
  spyro::controls::Load();

  rex::X_STATUS status = g_runtime->Setup(PPCImageConfig, std::move(config));
  if (XFAILED(status)) {
    error = fmt::format("runtime setup failed ({:08X})", status);
    return false;
  }
  if (PPCImageConfig.register_modules) PPCImageConfig.register_modules(g_runtime->kernel_state());

  status = g_runtime->LoadXexImage("game:\\default.xex");
  if (XFAILED(status)) {
    error = fmt::format("could not load default.xex ({:08X})", status);
    return false;
  }
  if (PPCImageConfig.rexcrt_heap &&
      !rex::kernel::crt::InitHeap(REXCVAR_GET(rexcrt_heap_size_mb), g_runtime->memory())) {
    error = "could not set up the game's heap";
    return false;
  }

  g_main_thread = g_runtime->PrepareModuleLaunch();
  if (!g_main_thread) {
    error = "could not start the game's main thread";
    return false;
  }
  g_main_thread->Resume();
  REXLOG_INFO("[switch] game started");
  return true;
}
}  // namespace

int MenuState() { return spyro::CurrentMenuId(); }

void FlushLog() { rex::FlushLogging(); }

void Log(const std::string& line) { REXLOG_INFO("{}", line); }

}  // namespace spyro::switch_app
