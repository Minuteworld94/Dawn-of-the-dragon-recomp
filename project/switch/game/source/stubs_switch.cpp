// Switch stand-ins (WORK_LOG 166) for the parts of our code the Switch build does not have yet:
// the achievements overlay, the controls screens, the hang finder and the PC platform layer
// (window, keyboard, mouse, fonts). Same interfaces as the PC files; they do nothing, or answer
// what a game without those parts needs.
#include <cctype>
#include <string>
#include <system_error>

#include "hang_dump.h"
#include "spyro_achievements.h"
#include "spyro_controls.h"
#include "spyro_platform.h"
#include "spyro_ui.h"
#include "switch_app.h"

// ---- achievements overlay (spyro_achievements.cpp): unlocks still happen (reXglue), not shown ----
namespace spyro::achievements {
void OnGameFrame() {}
void ToggleList() {}
void OpenList() {}
bool ListOpen() { return false; }
bool InputCaptured() { return false; }
void PadInput(uint16_t, int16_t, int16_t) {}
// Starts the overlay frame, as the real one does (test 13, WORK_LOG 167): test 12's FPS counter drew
// into a frame never started - window size 0 x 0 (every piece clipped away, nothing shown) and its
// pieces never cleared (they piled up every frame).
void BuildOverlay(float window_w, float window_h, float, float, float, float, bool) {
  ui::BeginFrame(window_w, window_h);
}
void SetFireFrames(const std::vector<std::vector<uint8_t>>&, uint32_t, uint32_t, uint32_t, float) {}
}  // namespace spyro::achievements

// ---- Customize controls (spyro_controls.cpp): the pad as it comes, no keyboard / mouse ----
namespace spyro::controls {
void Load() {}
void Attach(rex::ui::Window*, const std::filesystem::path&) {}
bool ProcessPad(uint32_t, Pad&, bool connected) { return connected; }
bool TakeMouseLook(float&, float&) { return false; }
bool PadCameraActive() { return false; }
bool MouseCameraEnabled() { return false; }
bool FilterKeystroke(uint16_t&, uint16_t) { return true; }
bool NextKeystroke(uint16_t&, uint16_t&) { return false; }
void OpenMenu() {}
bool MenuOpen() { return false; }
bool InputCaptured() { return false; }
bool KeyIsBound(int) { return false; }
void BuildOverlay(float, float, float, float, float, float, bool) {}
void OnGameTexture(uint32_t, uint32_t, uint32_t, uint32_t, const uint8_t*, uint32_t, int) {}
}  // namespace spyro::controls

// ---- hang finder (hang_dump.cpp): the text screen shows "no frame for N s" instead ----
namespace spyro::hang_dump {
void Start(int, int) {}
void Progress() {}
void AddSymbol(const void*, unsigned) {}
}  // namespace spyro::hang_dump

// ---- platform layer (spyro_platform.cpp) ----
namespace spyro::platform {
namespace {
void* g_window = nullptr;

bool SameNoCase(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  return true;
}
}  // namespace

void SetGameWindow(void* native) { g_window = native; }
void* GameWindow() { return g_window; }
bool GameWindowFocused() { return true; }  // the game is always in front
bool CloseGameWindow() {                   // the game's own "Quit"
  switch_app::RequestQuit();
  return true;
}
bool KeyDown(int) { return false; }
uint32_t KeyChar(int) { return 0; }
bool MousePosition(int&, int&) { return false; }
bool PlayWav(const std::vector<uint8_t>&) { return false; }  // sound: phase 4
std::vector<std::filesystem::path> FontFiles(int) { return {}; }
std::filesystem::path ExeDir() { return switch_app::HomeDir(); }

std::filesystem::path FindNoCase(std::filesystem::path root, std::initializer_list<const char*> parts) {
  for (const char* part : parts) {
    std::filesystem::path next = root / part;
    std::error_code ec;
    if (!std::filesystem::exists(next, ec)) {
      for (const auto& e : std::filesystem::directory_iterator(root, ec)) {
        if (SameNoCase(e.path().filename().string(), part)) {
          next = e.path();
          break;
        }
      }
    }
    root = next;
  }
  return root;
}

int CaptureStack(void**, int) { return 0; }
uintptr_t ExeBase() { return 0; }
}  // namespace spyro::platform
