// The game side of the Switch app (game_start.cpp, WORK_LOG 166).
#pragma once

#include <filesystem>
#include <string>

namespace spyro::switch_app {

// reXglue's log in log_dir (spyronx_N.log), before anything else runs.
void StartLogging(const std::filesystem::path& log_dir);

// Sets up the reXglue runtime, loads default.xex from game_dir and starts the game's main thread.
// false = it could not start (error says why).
bool StartGame(const std::filesystem::path& game_dir, const std::filesystem::path& user_dir, std::string& error);

// The game's menu state (spyro::CurrentMenuId: 0x24 = no menu, i.e. playing; -1 = not yet).
int MenuState();

void FlushLog();
void Log(const std::string& line);

}  // namespace spyro::switch_app
