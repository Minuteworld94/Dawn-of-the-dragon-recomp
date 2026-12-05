// The Switch app around the game (main_switch.cpp, WORK_LOG 166).
#pragma once

#include <filesystem>

namespace spyro::switch_app {

// The folder the .nro is in (sdmc:/switch/SpyroRecomp/): game/, user/, logs/, settings, reports.
std::filesystem::path HomeDir();

// Ends the app at the next turn of the main loop (the game's "Quit" in its menu, or the buttons).
void RequestQuit();
bool QuitRequested();

}  // namespace spyro::switch_app
