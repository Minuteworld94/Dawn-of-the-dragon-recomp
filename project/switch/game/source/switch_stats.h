// Frame-time measurement for the Switch speed test (phase 2, WORK_LOG 166). The renderer counts
// every Present; the main loop (main_switch.cpp) takes a summary twice a second.
#pragma once

#include <cstdint>

namespace spyro::switch_stats {

// A finished frame (D3D Present / Swap) and a draw call, from the game's render thread.
void OnFrame();
void CountDraw();

struct Period {
  uint32_t frames = 0;          // frames in the period
  double seconds = 0;           // length of the period
  double avg_ms = 0;            // mean frame time
  double max_ms = 0;            // slowest frame
  uint32_t draws = 0;           // draw calls in the last frame
  double since_last_frame = 0;  // seconds since the last frame (long = stuck or loading)
  // Test 7 (WORK_LOG 167): of the mean frame time, how long the thread that presents the frames
  // really ran on a CPU core (the rest it waited: for another thread, the GPU, or a busy core),
  // and which core it was on at its last frame.
  double cpu_ms = 0;
  int core = -1;
  uint32_t video_frames = 0;  // test 12: frames that showed a new movie picture (MarkVideoFrame)
};
// Everything since the last call (main thread).
Period Take();

// Test 7: how busy each of the 3 game cores was since the last call, 0..100 (-1 = not measured
// yet). StartCoreMonitor starts the samplers behind it (one tiny thread per core, awake twice a
// second), once, before the game starts.
void StartCoreMonitor();
void CoreBusy(int busy[3]);

// Test 12 (WORK_LOG 167): plume, when a frame uploads a new movie picture (a big 8-bit plane: the
// Bink movies' Y / U / V). Counted per period; while movies play outside the level the profiler
// samples into its own set.
void MarkVideoFrame();

// Test 9 (WORK_LOG 167): where the game's main thread spends its time in the level - a sample of
// its position every 2 ms. StartProfiler once before the game starts (false = the system doesn't
// allow it); WriteProfile writes the counts so far (addresses for the PC tools) to `path`, and
// (test 12) those taken while movies play outside the level to `video_path`.
bool StartProfiler();
void WriteProfile(const char* path, const char* video_path);
// Test 12: which clock the profile samples count under (the CPU measured over 1100 MHz).
void SetOverclocked(bool overclocked);

// Totals for the report, kept per bucket (0 = normal CPU clock, 1 = overclocked: over 1100 MHz) while the game is
// being played; frames over 250 ms (loading) are counted apart.
struct Totals {
  uint64_t frames = 0;
  double seconds = 0;
  uint64_t fps60 = 0;     // under 16.9 ms
  uint64_t fps30 = 0;     // 16.9 - 33.6 ms
  uint64_t fps20 = 0;     // 33.6 - 50 ms
  uint64_t slower = 0;    // 50 - 250 ms
  uint64_t pauses = 0;    // over 250 ms
  double worst_ms = 0;    // slowest frame under 250 ms
};
void SetBucket(int bucket);  // -1 = not counting (menus, loading, start-up)
Totals GetTotals(int bucket);

}  // namespace spyro::switch_stats
