#include "switch_stats.h"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace spyro::switch_stats {
namespace {

using Clock = std::chrono::steady_clock;

std::mutex g_mutex;
Clock::time_point g_last_frame{};
Clock::time_point g_period_start = Clock::now();
uint32_t g_frames = 0;
double g_sum_ms = 0, g_max_ms = 0;
uint32_t g_draws_now = 0, g_draws_last = 0;
std::atomic<int> g_bucket{-1};
Totals g_totals[2];

// The presenting thread's own CPU time (test 7, WORK_LOG 167).
uint64_t g_thread_ticks = 0;
double g_sum_cpu_ms = 0;
int g_core = -1;

// Time the calling thread has run on a core, in system ticks (19.2 MHz).
uint64_t ThreadTicks() {
  uint64_t t = 0;
  if (R_FAILED(svcGetInfo(&t, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX))) return 0;
  return t;
}

double TicksToMs(uint64_t ticks) { return double(armTicksToNs(ticks)) / 1e6; }

// Core samplers: each pinned to its core, it reads that core's idle time (the kernel only tells a
// thread about the core it runs on).
struct CoreSample {
  std::atomic<uint64_t> idle{0}, tick{0};
};
CoreSample g_core_samples[3];
Thread g_core_threads[3];

void CoreSampler(void* arg) {
  const int c = int(reinterpret_cast<intptr_t>(arg));
  for (;;) {
    uint64_t idle = 0;
    if (R_SUCCEEDED(svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, UINT64_MAX))) {
      g_core_samples[c].idle.store(idle);
      g_core_samples[c].tick.store(armGetSystemTick());
    }
    svcSleepThread(500000000ll);
  }
}

// Game-thread profiler (tests 9-10, WORK_LOG 167): every 2 ms while in the level, the thread that
// presents the frames (the game's main thread: game code + plume) is paused for a moment; where it
// is (pc) and its call stack are read, and it goes on. Test 10: the stack is the frame-pointer
// chain (all our code keeps frame records: stp x29, x30 / mov x29, sp), read only inside the
// thread's own stack mapping. Nothing between the pause and the go-on takes a lock or allocates
// (a paused thread may hold the allocator's lock). Addresses are as in memory: the check line
// (WriteProfile's own address) lets the PC tool find where the program was loaded - test 9's
// "minus __start__" did nothing (libnx's __start__ is an absolute symbol, 0).
constexpr int kMaxFrames = 20;
struct StackEntry {
  uint32_t count = 0, n = 0;
  uint64_t frames[kMaxFrames];
};
// Test 12: two sets - 0 = in the level (profile.txt), 1 = movies outside the level
// (profile_video.txt). Distinct whole stacks kept: memory is nearly all in use.
struct ProfSet {
  size_t max_stacks;
  std::unordered_map<uint64_t, uint32_t> pc, inclusive;
  std::unordered_map<uint64_t, StackEntry> stacks;
  uint64_t samples[2] = {}, stacks_dropped = 0;  // samples: [0] normal clock, [1] overclocked
};
std::atomic<Handle> g_game_thread{INVALID_HANDLE};
std::mutex g_prof_mutex;
ProfSet g_prof[2] = {{6000}, {2000}};
uint64_t g_prof_failed = 0;
Thread g_prof_thread;
std::atomic<bool> g_overclocked{false};
// Movies (test 12): plume's mark, taken at the next frame; the time of the last movie frame.
std::atomic<bool> g_video_mark{false};
std::atomic<uint64_t> g_last_video_tick{0};
uint32_t g_video_frames = 0;  // this period (g_mutex)

void ProfSampler(void*) {
  ThreadContext ctx;
  uint64_t frames[kMaxFrames];
  uint64_t stack_lo = 0, stack_hi = 0;  // the game thread's stack mapping
  for (;;) {
    svcSleepThread(2000000ll);
    const int bucket = g_bucket.load();
    const Handle h = g_game_thread.load();
    const uint64_t last_video = g_last_video_tick.load();
    const bool video = bucket < 0 && last_video && armTicksToNs(armGetSystemTick() - last_video) < 250000000ull;
    const int set = bucket == 0 || bucket == 1 ? 0 : video ? 1 : -1;
    if (set < 0 || h == INVALID_HANDLE) continue;
    if (R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) {
      std::lock_guard<std::mutex> lock(g_prof_mutex);
      ++g_prof_failed;
      continue;
    }
    const Result rc = svcGetThreadContext3(&ctx, h);
    int n = 0;
    if (R_SUCCEEDED(rc)) {
      const uint64_t sp = ctx.sp;
      if (sp < stack_lo || sp >= stack_hi) {
        MemoryInfo info{};
        u32 page = 0;
        if (R_SUCCEEDED(svcQueryMemory(&info, &page, sp)) && (info.perm & Perm_R)) {
          stack_lo = info.addr;
          stack_hi = info.addr + info.size;
        } else {
          stack_lo = stack_hi = 0;
        }
      }
      frames[n++] = ctx.pc.x;
      frames[n++] = ctx.lr;  // the caller if pc is in a function without its own frame (yet)
      uint64_t fp = ctx.fp;
      while (n < kMaxFrames && fp >= sp && fp >= stack_lo && fp + 16 <= stack_hi && (fp & 7) == 0) {
        const uint64_t next = reinterpret_cast<const uint64_t*>(fp)[0];
        const uint64_t ret = reinterpret_cast<const uint64_t*>(fp)[1];
        if (!ret) break;
        if (!(n == 2 && ret == ctx.lr)) frames[n++] = ret;  // lr already saved by this function
        if (next <= fp) break;  // frames go up the stack
        fp = next;
      }
    }
    svcSetThreadActivity(h, ThreadActivity_Runnable);
    std::lock_guard<std::mutex> lock(g_prof_mutex);
    if (R_FAILED(rc)) {
      ++g_prof_failed;
      continue;
    }
    ProfSet& ps = g_prof[set];
    ++ps.samples[set == 0 ? bucket : g_overclocked.load() ? 1 : 0];
    ++ps.pc[frames[0]];
    // Inclusive: each return address once per sample (frames[0] is the pc itself).
    uint64_t hash = 1469598103934665603ull;
    for (int i = 0; i < n; ++i) {
      hash = (hash ^ frames[i]) * 1099511628211ull;
      if (i == 0) continue;
      bool seen = false;
      for (int j = 1; j < i && !seen; ++j) seen = frames[j] == frames[i];
      if (!seen) ++ps.inclusive[frames[i]];
    }
    auto it = ps.stacks.find(hash);
    if (it == ps.stacks.end()) {
      if (ps.stacks.size() >= ps.max_stacks) {
        ++ps.stacks_dropped;
        continue;
      }
      StackEntry& e = ps.stacks[hash];
      e.n = uint32_t(n);
      for (int i = 0; i < n; ++i) e.frames[i] = frames[i];
      it = ps.stacks.find(hash);
    }
    ++it->second.count;
  }
}

void WriteProfileSet(int set, const char* path) {
  std::vector<std::pair<uint64_t, uint32_t>> pcs, incl;
  std::vector<StackEntry> stacks;
  uint64_t samples[2], failed, dropped;
  {
    std::lock_guard<std::mutex> lock(g_prof_mutex);
    const ProfSet& ps = g_prof[set];
    pcs.assign(ps.pc.begin(), ps.pc.end());
    incl.assign(ps.inclusive.begin(), ps.inclusive.end());
    stacks.reserve(ps.stacks.size());
    for (const auto& kv : ps.stacks) stacks.push_back(kv.second);
    samples[0] = ps.samples[0];
    samples[1] = ps.samples[1];
    failed = g_prof_failed;
    dropped = ps.stacks_dropped;
  }
  if (!samples[0] && !samples[1]) return;
  auto by_count = [](const auto& a, const auto& b) { return a.second > b.second; };
  std::sort(pcs.begin(), pcs.end(), by_count);
  std::sort(incl.begin(), incl.end(), by_count);
  std::sort(stacks.begin(), stacks.end(), [](const StackEntry& a, const StackEntry& b) { return a.count > b.count; });
  FILE* f = std::fopen(path, "w");
  if (!f) return;
  std::fprintf(f, "SpyroNX game-thread profile (test 14, WORK_LOG 167): samples every 2 ms %s\n",
               set == 0 ? "in the level" : "while movies play (outside the level)");
  std::fprintf(f, "samples: %llu at the normal clock, %llu overclocked (over 1100 MHz), %llu failed\n",
               static_cast<unsigned long long>(samples[0]), static_cast<unsigned long long>(samples[1]),
               static_cast<unsigned long long>(failed));
  // Check for the PC tools: this function's own address in memory (nm's address + load address).
  std::fprintf(f, "check: spyro::switch_stats::WriteProfile at %llx\n",
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&WriteProfile)));
  std::fprintf(f, "stacks: %zu distinct kept, %llu samples with a new stack after the limit\n", stacks.size(),
               static_cast<unsigned long long>(dropped));
  std::fprintf(f, "\n[pc] address count\n");
  for (const auto& p : pcs) std::fprintf(f, "%llx %u\n", static_cast<unsigned long long>(p.first), p.second);
  std::fprintf(f, "\n[inclusive] return-address count\n");
  for (const auto& p : incl) std::fprintf(f, "%llx %u\n", static_cast<unsigned long long>(p.first), p.second);
  std::fprintf(f, "\n[stacks] count pc caller caller...\n");
  for (size_t i = 0; i < stacks.size() && i < 1500; ++i) {
    std::fprintf(f, "%u", stacks[i].count);
    for (uint32_t k = 0; k < stacks[i].n; ++k) std::fprintf(f, " %llx", static_cast<unsigned long long>(stacks[i].frames[k]));
    std::fprintf(f, "\n");
  }
  std::fclose(f);
}

}  // namespace

bool StartProfiler() {
  if (!envIsSyscallHinted(0x32) || !envIsSyscallHinted(0x33)) return false;  // pause / read a thread
  // Priority 0x24 like the core samplers (above the game's 0x2C); any core.
  if (R_FAILED(threadCreate(&g_prof_thread, ProfSampler, nullptr, nullptr, 0x4000, 0x24, -2))) return false;
  return R_SUCCEEDED(threadStart(&g_prof_thread));
}

void WriteProfile(const char* path, const char* video_path) {
  WriteProfileSet(0, path);
  WriteProfileSet(1, video_path);
}

void SetOverclocked(bool overclocked) { g_overclocked = overclocked; }

void MarkVideoFrame() { g_video_mark = true; }

void OnFrame() {
  auto now = Clock::now();
  const uint64_t ticks = ThreadTicks();
  const int core = int(svcGetCurrentProcessorNumber());
  if (g_game_thread.load() == INVALID_HANDLE) g_game_thread.store(threadGetCurHandle());
  const bool video = g_video_mark.exchange(false);
  if (video) g_last_video_tick = armGetSystemTick();
  std::lock_guard<std::mutex> lock(g_mutex);
  if (video) ++g_video_frames;
  if (g_last_frame != Clock::time_point{}) {
    double ms = std::chrono::duration<double, std::milli>(now - g_last_frame).count();
    ++g_frames;
    g_sum_ms += ms;
    g_max_ms = std::max(g_max_ms, ms);
    if (ticks > g_thread_ticks && g_thread_ticks) g_sum_cpu_ms += TicksToMs(ticks - g_thread_ticks);
    int bucket = g_bucket;
    if (bucket == 0 || bucket == 1) {
      Totals& t = g_totals[bucket];
      if (ms >= 250.0) {
        ++t.pauses;
      } else {
        ++t.frames;
        t.seconds += ms / 1000.0;
        if (ms < 16.9) ++t.fps60;
        else if (ms < 33.6) ++t.fps30;
        else if (ms < 50.0) ++t.fps20;
        else ++t.slower;
        t.worst_ms = std::max(t.worst_ms, ms);
      }
    }
  }
  g_last_frame = now;
  g_thread_ticks = ticks;
  g_core = core;
  g_draws_last = g_draws_now;
  g_draws_now = 0;
}

void CountDraw() {
  std::lock_guard<std::mutex> lock(g_mutex);
  ++g_draws_now;
}

Period Take() {
  auto now = Clock::now();
  std::lock_guard<std::mutex> lock(g_mutex);
  Period p;
  p.frames = g_frames;
  p.seconds = std::chrono::duration<double>(now - g_period_start).count();
  p.avg_ms = g_frames ? g_sum_ms / g_frames : 0;
  p.max_ms = g_max_ms;
  p.draws = g_draws_last;
  p.since_last_frame =
      g_last_frame == Clock::time_point{} ? -1.0 : std::chrono::duration<double>(now - g_last_frame).count();
  p.cpu_ms = g_frames ? g_sum_cpu_ms / g_frames : 0;
  p.core = g_core;
  p.video_frames = g_video_frames;
  g_video_frames = 0;
  g_frames = 0;
  g_sum_ms = g_max_ms = g_sum_cpu_ms = 0;
  g_period_start = now;
  return p;
}

void StartCoreMonitor() {
  for (int c = 0; c < 3; ++c) {
    // Priority 0x24: above the game's threads (0x2C), so a fully busy core still gets sampled;
    // it runs a few microseconds twice a second.
    if (R_SUCCEEDED(threadCreate(&g_core_threads[c], CoreSampler, reinterpret_cast<void*>(intptr_t(c)), nullptr,
                                 0x2000, 0x24, c)))
      threadStart(&g_core_threads[c]);
  }
}

void CoreBusy(int busy[3]) {
  static uint64_t s_idle[3] = {}, s_tick[3] = {};
  for (int c = 0; c < 3; ++c) {
    const uint64_t tick = g_core_samples[c].tick.load(), idle = g_core_samples[c].idle.load();
    busy[c] = -1;
    if (s_tick[c] && tick > s_tick[c] && idle >= s_idle[c]) {
      double idle_part = double(idle - s_idle[c]) / double(tick - s_tick[c]);
      busy[c] = std::clamp(int(100.0 * (1.0 - idle_part) + 0.5), 0, 100);
    }
    s_idle[c] = idle;
    s_tick[c] = tick;
  }
}

void SetBucket(int bucket) { g_bucket = bucket; }

Totals GetTotals(int bucket) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return bucket == 0 || bucket == 1 ? g_totals[bucket] : Totals{};
}

}  // namespace spyro::switch_stats
