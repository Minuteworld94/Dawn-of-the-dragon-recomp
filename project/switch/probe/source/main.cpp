// SpyroNX Probe - phase 1 of the Switch port (WORK_LOG 165). Answers the port's two big questions
// on the real console before the big work starts:
//   1. memory: does the app get the full application memory (title takeover), and can it place
//      memory at chosen spots of a 4 GB window (the Xbox 360 game's memory layout)?
//   2. speed: the shared speed test (bench.h) at the normal clock and with the CPU boost
//      (1785 MHz, what games use while loading) - compared with the PC run of the same test.
// Results: on screen, in sdmc:/switch/SpyroRecomp/probe_result.txt, and back to the PC when the
// probe was sent with nxlink (project\switch\send-probe.ps1).
#include <switch.h>

#include <arpa/inet.h>  // struct in_addr (nxlink host)
#include <sys/stat.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "bench.h"

extern "C" char* fake_heap_start;  // libnx's newlib heap bounds
extern "C" char* fake_heap_end;

namespace {

FILE* g_log = nullptr;
int g_sock = -1;

void Out(const char* fmt, ...) {
  char buf[640];
  va_list a;
  va_start(a, fmt);
  int n = std::vsnprintf(buf, sizeof(buf), fmt, a);
  va_end(a);
  if (n < 0) return;
  std::fputs(buf, stdout);  // the on-screen console
  if (g_log) {
    std::fputs(buf, g_log);
    std::fflush(g_log);
  }
  if (g_sock >= 0) write(g_sock, buf, std::strlen(buf));
  consoleUpdate(nullptr);
}

u64 Info(u32 id) {
  u64 v = 0;
  svcGetInfo(&v, id, CUR_PROCESS_HANDLE, 0);
  return v;
}

double MB(u64 bytes) { return double(bytes) / (1024.0 * 1024.0); }

void Clocks(u32& cpu, u32& gpu, u32& emc) {
  cpu = gpu = emc = 0;
  if (hosversionAtLeast(8, 0, 0)) {
    if (R_FAILED(clkrstInitialize())) return;
    const PcvModuleId ids[3] = {PcvModuleId_CpuBus, PcvModuleId_GPU, PcvModuleId_EMC};
    u32* outs[3] = {&cpu, &gpu, &emc};
    for (int i = 0; i < 3; ++i) {
      ClkrstSession s;
      if (R_SUCCEEDED(clkrstOpenSession(&s, ids[i], 3))) {
        clkrstGetClockRate(&s, outs[i]);
        clkrstCloseSession(&s);
      }
    }
    clkrstExit();
  } else if (R_SUCCEEDED(pcvInitialize())) {
    pcvGetClockRate(PcvModule_CpuBus, &cpu);
    pcvGetClockRate(PcvModule_GPU, &gpu);
    pcvGetClockRate(PcvModule_EMC, &emc);
    pcvExit();
  }
}

void ReportClocks(const char* when) {
  u32 cpu, gpu, emc;
  Clocks(cpu, gpu, emc);
  Out("  clocks %s: CPU %u MHz, GPU %u MHz, memory %u MHz\n", when, cpu / 1000000, gpu / 1000000, emc / 1000000);
}

void SpeedTest(const char* label) {
  Out("\n[speed test - %s] (takes a while, please wait)\n", label);
  ReportClocks("now");
  auto results = bench::RunAll();
  for (const auto& r : results)
    Out("  %-34s %8.1f ms  (check %llu)\n", r.name, r.ms, static_cast<unsigned long long>(r.check % 1000));
}

// The guest memory layout needs memory at chosen offsets of a 4 GB window: code memory (the
// homebrew JIT mechanism) maps heap pages at an address we pick.
void TestCodeMemory() {
  Out("\n[memory placement A: code memory in a 4 GB window]\n");
  Out("  allowed: CreateCodeMemory %s, ControlCodeMemory %s\n", envIsSyscallHinted(0x4B) ? "yes" : "NO",
      envIsSyscallHinted(0x4C) ? "yes" : "NO");
  const u64 window = 0x100000000ull, chunk = 64ull << 20;
  virtmemLock();
  void* w = virtmemFindCodeMemory(window, 0x200000);
  VirtmemReservation* rv = w ? virtmemAddReservation(w, window) : nullptr;
  virtmemUnlock();
  if (!w || !rv) {
    Out("  RESULT: could not reserve a 4 GB window\n");
    return;
  }
  Out("  reserved a 4 GB window at %p\n", w);
  struct Map {
    u64 offset;
    void* src = nullptr;
    Handle handle = 0;
    bool mapped = false;
  } maps[2] = {{0xA0000000ull}, {0x40000000ull}};
  int good = 0;
  for (auto& m : maps) {
    m.src = std::aligned_alloc(0x1000, chunk);
    if (!m.src) {
      Out("  no heap memory for the test\n");
      continue;
    }
    Result rc = svcCreateCodeMemory(&m.handle, m.src, chunk);
    if (R_FAILED(rc)) {
      Out("  CreateCodeMemory failed: 0x%X\n", rc);
      continue;
    }
    u8* dst = static_cast<u8*>(w) + m.offset;
    rc = svcControlCodeMemory(m.handle, CodeMapOperation_MapOwner, dst, chunk, Perm_Rw);
    if (R_FAILED(rc)) {
      Out("  map at window + 0x%llX failed: 0x%X\n", static_cast<unsigned long long>(m.offset), rc);
      continue;
    }
    m.mapped = true;
    u32* p = reinterpret_cast<u32*>(dst);
    for (u64 i = 0; i < chunk / 4; i += 1024) p[i] = u32(i ^ m.offset);
    bool ok = true;
    for (u64 i = 0; i < chunk / 4; i += 1024) ok &= p[i] == u32(i ^ m.offset);
    Out("  64 MB at window + 0x%llX: %s\n", static_cast<unsigned long long>(m.offset), ok ? "written and read back OK" : "DATA WRONG");
    good += ok;
  }
  for (auto& m : maps) {
    if (m.mapped) svcControlCodeMemory(m.handle, CodeMapOperation_UnmapOwner, static_cast<u8*>(w) + m.offset, chunk, 0);
    if (m.handle) svcCloseHandle(m.handle);
    std::free(m.src);
  }
  virtmemLock();
  virtmemRemoveReservation(rv);
  virtmemUnlock();
  Out("  RESULT: %s\n", good == 2 ? "WORKS" : "does not work");
}

// The other way: fresh memory mapped straight into the alias region (needs a system resource).
void TestPhysicalMemory() {
  Out("\n[memory placement B: physical memory in the alias region]\n");
  u64 resource = Info(InfoType_SystemResourceSizeTotal);
  u64 base = Info(InfoType_AliasRegionAddress), size = Info(InfoType_AliasRegionSize);
  Out("  system resource %.1f MB, alias region %.1f GB\n", MB(resource), double(size) / (1u << 30));
  if (!resource) {
    Out("  RESULT: not available for this app (no system resource)\n");
    return;
  }
  const u64 chunk = 64ull << 20;
  u64 addr = (base + size / 2) & ~u64(0x1FFFFF);
  MemoryInfo mi{};
  u32 pi = 0;
  svcQueryMemory(&mi, &pi, addr);
  if (mi.type != MemType_Unmapped || mi.addr + mi.size < addr + chunk) {
    Out("  RESULT: no free spot found to test\n");
    return;
  }
  Result rc = svcMapPhysicalMemory(reinterpret_cast<void*>(addr), chunk);
  if (R_FAILED(rc)) {
    Out("  RESULT: map failed: 0x%X\n", rc);
    return;
  }
  u32* p = reinterpret_cast<u32*>(addr);
  for (u64 i = 0; i < chunk / 4; i += 1024) p[i] = u32(i * 3);
  bool ok = true;
  for (u64 i = 0; i < chunk / 4; i += 1024) ok &= p[i] == u32(i * 3);
  svcUnmapPhysicalMemory(reinterpret_cast<void*>(addr), chunk);
  Out("  RESULT: %s\n", ok ? "WORKS" : "DATA WRONG");
}

}  // namespace

int main(int argc, char** argv) {
  consoleInit(nullptr);
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  PadState pad;
  padInitializeDefault(&pad);

  mkdir("sdmc:/switch", 0777);
  mkdir("sdmc:/switch/SpyroRecomp", 0777);
  g_log = std::fopen("sdmc:/switch/SpyroRecomp/probe_result.txt", "w");
  if (__nxlink_host.s_addr != 0 && R_SUCCEEDED(socketInitializeDefault())) g_sock = nxlinkConnectToHost(false, false);

  Out("SpyroNX Probe 2 - Spyro: Dawn of the Dragon recomp, Switch test\n");
  Out("=================================================================\n");
  u32 v = hosversionGet();
  Out("firmware %u.%u.%u, sent over Wi-Fi: %s\n", HOSVER_MAJOR(v), HOSVER_MINOR(v), HOSVER_MICRO(v), g_sock >= 0 ? "yes" : "no");

  AppletType type = appletGetAppletType();
  bool full = type == AppletType_Application || type == AppletType_SystemApplication;
  Out("mode: %s\n", full ? "full memory (started through a game - good)"
                         : "LIMITED memory (started from the Album) - for real tests hold R while starting a game");
  if (full) Out("screen: %s\n", appletGetOperationMode() == AppletOperationMode_Console ? "TV (docked)" : "handheld");

  Out("\n[memory]\n");
  Out("  total for this app %.0f MB, in use %.0f MB\n", MB(Info(InfoType_TotalMemorySize)), MB(Info(InfoType_UsedMemorySize)));
  Out("  heap region %.1f GB, stack region %.1f GB, address space %.0f GB\n", double(Info(InfoType_HeapRegionSize)) / (1u << 30),
      double(Info(InfoType_StackRegionSize)) / (1u << 30), double(Info(InfoType_AslrRegionSize)) / (1u << 30));
  // The C library's heap (what malloc can hand out). Probe 1 tried mallocs instead - they
  // "succeeded" far beyond the real memory in Album mode, so that number meant nothing.
  Out("  heap for malloc: %.0f MB (the game needs roughly 1-1.5 GB in all)\n",
      MB(u64(fake_heap_end - fake_heap_start)));

  TestCodeMemory();
  TestPhysicalMemory();

  FsFileSystem sd;
  if (R_SUCCEEDED(fsOpenSdCardFileSystem(&sd))) {
    s64 free_bytes = 0, total = 0;
    fsFsGetFreeSpace(&sd, "/", &free_bytes);
    fsFsGetTotalSpace(&sd, "/", &total);
    Out("\n[SD card] %.1f GB free of %.1f GB (the game files need 6.7 GB)\n", double(free_bytes) / (1ull << 30),
        double(total) / (1ull << 30));
    fsFsClose(&sd);
  }

  SpeedTest("normal clock");
  if (full && hosversionAtLeast(7, 0, 0) && R_SUCCEEDED(appletSetCpuBoostMode(ApmCpuBoostMode_FastLoad))) {
    svcSleepThread(200'000'000);
    SpeedTest("CPU boost, like an overclock");
    appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
  }

  Out("\nDone. Results saved to SD card: switch/SpyroRecomp/probe_result.txt\n");
  Out("Press + to exit.\n");
  if (g_log) std::fclose(g_log);
  g_log = nullptr;
  while (appletMainLoop()) {
    padUpdate(&pad);
    if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
    consoleUpdate(nullptr);
  }
  if (g_sock >= 0) close(g_sock);
  socketExit();
  consoleExit(nullptr);
  return 0;
}
