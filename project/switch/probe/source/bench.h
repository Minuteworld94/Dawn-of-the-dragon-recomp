// Speed test shared by the Switch probe and its PC twin (bench_pc.cpp), so the two can be compared
// directly (WORK_LOG 165). Each test is a rough stand-in for what the recompiled game does:
//   guest_cache  - big-endian loads / stores, integer maths and branches on a small (1 MB) working
//                  set: the recompiled game code's typical diet
//   guest_memory - the same over 64 MB: memory latency
//   float_math   - 4x4 matrix transforms + normalize (game maths, scalar floats)
//   memcpy       - copying 32 MB blocks: memory bandwidth (texture / vertex uploads)
#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace bench {

struct Result {
  const char* name;
  double ms;
  uint64_t check;  // keeps the compiler from dropping the work
};

inline double Now() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline uint32_t Load32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
inline void Store32(uint8_t* p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}

inline uint64_t GuestLoop(uint8_t* mem, uint32_t size, uint32_t iterations) {
  uint32_t mask = (size - 1) & ~3u, x = 12345u, acc = 0;
  for (uint32_t i = 0; i < iterations; ++i) {
    x = x * 1664525u + 1013904223u;
    uint32_t a = (x >> 6) & mask;
    uint32_t v = Load32(mem + a);
    acc += v ^ (x >> 13);
    if (acc & 0x10) Store32(mem + ((a + 64) & mask), acc);
    else acc = (acc << 3) | (acc >> 29);
  }
  return acc;
}

inline uint64_t FloatLoop(uint32_t rounds) {
  const int n = 4096;
  std::vector<float> v(n * 4);
  for (int i = 0; i < n * 4; ++i) v[i] = float(i % 97) * 0.01f + 0.5f;
  float m[16] = {0.9f, 0.1f, 0.0f, 0.0f, -0.1f, 0.9f, 0.05f, 0.0f, 0.0f, -0.05f, 0.95f, 0.0f, 0.1f, 0.2f, 0.3f, 1.0f};
  double sum = 0;
  for (uint32_t r = 0; r < rounds; ++r) {
    for (int i = 0; i < n; ++i) {
      float* p = &v[i * 4];
      float x = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + p[3] * m[12];
      float y = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + p[3] * m[13];
      float z = p[0] * m[2] + p[1] * m[6] + p[2] * m[10] + p[3] * m[14];
      float len = std::sqrt(x * x + y * y + z * z) + 1e-6f;
      p[0] = x / len + 0.5f;
      p[1] = y / len + 0.5f;
      p[2] = z / len + 0.5f;
    }
    sum += v[r % (n * 4)];
  }
  return uint64_t(sum * 1000.0);
}

inline uint64_t CopyLoop(uint32_t rounds) {
  const size_t size = 32u << 20;
  std::vector<uint8_t> a(size, 1), b(size, 2);
  uint64_t check = 0;
  for (uint32_t r = 0; r < rounds; ++r) {
    std::memcpy(r & 1 ? a.data() : b.data(), r & 1 ? b.data() : a.data(), size);
    check += a[r * 4099 % size];
  }
  return check;
}

// Runs everything; the sizes are fixed so both machines do the same work.
inline std::vector<Result> RunAll() {
  std::vector<Result> out;
  std::vector<uint8_t> small(1u << 20, 7), big(64u << 20, 7);
  double t = Now();
  uint64_t c = GuestLoop(small.data(), uint32_t(small.size()), 60'000'000u);
  out.push_back({"guest_cache  (60M ops, 1 MB)", Now() - t, c});
  t = Now();
  c = GuestLoop(big.data(), uint32_t(big.size()), 10'000'000u);
  out.push_back({"guest_memory (10M ops, 64 MB)", Now() - t, c});
  t = Now();
  c = FloatLoop(600);
  out.push_back({"float_math   (600 x 4096 verts)", Now() - t, c});
  t = Now();
  c = CopyLoop(20);
  out.push_back({"memcpy       (20 x 32 MB)", Now() - t, c});
  return out;
}

}  // namespace bench
