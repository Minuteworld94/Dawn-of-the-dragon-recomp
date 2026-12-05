// The game from its Xbox 360 disc image (test 14, WORK_LOG 167): SpyroNX-Setup.exe unpacks the ISO
// on the PC into the folder that goes on the Switch's SD card. XDVDFS reader as in the PC launchers
// (project\launcher\launcher.cpp, launcher_linux.cpp). Plain C++ (std::filesystem + stdio), tested
// against the real disc image: every file byte-identical to an extracted copy (WORK_LOG 167).
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace spyro::switch_app {

// The game's disc image in `dir`: name.iso, or name.iso.001, .002, ... (7-Zip "Split file" parts,
// read as one). Empty if there is none.
std::filesystem::path FindIso(const std::filesystem::path& dir);

// True if `path` is a disc image name this reader takes (.iso or .iso.001).
bool IsIsoName(const std::filesystem::path& path);

// A file in the image's top folder (name compared without case), e.g. "default.xex". Returns ""
// when read, else what went wrong.
std::string ReadIsoFile(const std::filesystem::path& iso, const std::string& name, std::vector<uint8_t>& out);

// Unpacks the image's game files into `target` (written to target + ".partial", renamed when
// complete; the console's system update folder is left out). `free_bytes` = free space where
// `target` goes (0 = unknown, not checked). `progress(done, total)` after each piece; false stops
// the unpack. Returns "" when done, else what went wrong (UTF-8).
std::string UnpackIso(const std::filesystem::path& iso, const std::filesystem::path& target, uint64_t free_bytes,
                      const std::function<bool(uint64_t done, uint64_t total)>& progress);

// The bytes UnpackIso writes (the game's files; 0 if the image can't be read).
uint64_t IsoGameBytes(const std::filesystem::path& iso);

}  // namespace spyro::switch_app
