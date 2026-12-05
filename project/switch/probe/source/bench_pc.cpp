// The probe's speed test on the PC, for comparison with the Switch (WORK_LOG 165).
// Build: clang++ -O2 -std=c++20 bench_pc.cpp -o bench_pc.exe  (project\switch\build-probe.ps1)
#include "bench.h"

int main() {
  std::printf("SpyroNX probe speed test - PC\n");
  for (int run = 0; run < 2; ++run) {  // the first run warms up caches and clocks
    auto results = bench::RunAll();
    if (run == 0) continue;
    for (const auto& r : results) std::printf("  %-34s %8.1f ms  (check %llu)\n", r.name, r.ms,
                                               static_cast<unsigned long long>(r.check % 1000));
  }
  return 0;
}
