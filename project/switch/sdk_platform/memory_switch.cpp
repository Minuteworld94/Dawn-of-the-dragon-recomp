// Guest memory for the reXglue runtime on the Nintendo Switch (WORK_LOG 166) - replaces the SDK's
// memory_posix.cpp (mmap / shared memory, which Horizon does not have).
//
// One 4 GB window of address space is reserved at start-up (libnx virtmem, "code memory" region);
// the guest's 32-bit addresses are offsets into it. Memory is placed into the window only where
// the guest commits it, in 4 MB pieces (a run of empty pieces at once): zeroed heap pages mapped
// read / write at the right spot of the window.
//   Main way: svcMapProcessCodeMemory on our own process handle (hbloader passes it) +
//     svcSetProcessMemoryPermission RW - plain page-table mappings, no limit on how many (what
//     libnx's JIT does).
//   Fallback: a code memory object per run (svcCreateCodeMemory + svcControlCodeMemory MapOwner,
//     the way probe 1/2 verified). Horizon has only a handful of those objects FOR THE WHOLE SYSTEM -
//     test 2's first runs ran out after a few pieces (BaseHeap::Alloc failed, then a crash at the
//     next 4 MB boundary) - so this way places 64 MB-aligned blocks to need as few as possible.
// The physical views share one copy (xmemory.h detail::SwitchFold), so no aliasing is needed.
// Page protection is not emulated (everything placed is read / write).
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/memory/mapped_memory.h>
#include <rex/platform/dynlib.h>

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

namespace rex::memory {
namespace {

constexpr u64 kWindowSize = 0x100000000ull;  // the guest's 4 GB
constexpr u64 kPiece = 4ull << 20;           // placement granularity
constexpr size_t kPieces = size_t(kWindowSize / kPiece);
constexpr size_t kCodeMemoryBlock = size_t((64ull << 20) / kPiece);  // fallback: 64 MB-aligned blocks

struct Piece {
  bool placed = false;
  Handle handle = INVALID_HANDLE;  // fallback way: the code memory object (first piece of a run)
  void* source = nullptr;          // the run's heap pages (first piece of a run)
  u64 size = 0;                    // bytes of the run (first piece of a run)
};

enum class Way { kUnknown, kProcessCode, kCodeMemory };

std::mutex g_mutex;
u8* g_window = nullptr;
std::vector<Piece> g_pieces;
std::atomic<uint32_t> g_unmap_generation{0};
Way g_way = Way::kUnknown;
bool g_process_code_worked = false;  // at least one placement succeeded the main way
u64 g_placed_bytes = 0;

const char* WayName(Way way) {
  return way == Way::kProcessCode ? "process code mapping" : way == Way::kCodeMemory ? "code memory objects" : "?";
}

void PickWay() {
  if (g_way != Way::kUnknown) return;
  Handle self = envGetOwnProcessHandle();
  bool hinted = envIsSyscallHinted(0x77) && envIsSyscallHinted(0x73);  // MapProcessCodeMemory, SetProcessMemoryPermission
  g_way = (self != INVALID_HANDLE && hinted) ? Way::kProcessCode : Way::kCodeMemory;
  REXLOG_INFO("[switch/memory] own process handle {}, syscalls 0x77/0x73 {} -> placing guest memory by {}",
              self != INVALID_HANDLE ? "yes" : "no", hinted ? "allowed" : "not allowed", WayName(g_way));
}

bool InWindow(const void* p, size_t length = 1) {
  auto a = reinterpret_cast<const u8*>(p);
  return g_window && a >= g_window && a + length <= g_window + kWindowSize;
}

bool ReserveWindow() {
  if (g_window) return true;
  virtmemLock();
  void* w = virtmemFindCodeMemory(kWindowSize, 0x200000);
  if (w && virtmemAddReservation(w, kWindowSize)) g_window = static_cast<u8*>(w);
  virtmemUnlock();
  if (g_window) g_pieces.resize(kPieces);
  return g_window != nullptr;
}

void LogFailure(const char* step, Result rc, size_t first, u64 size) {
  REXLOG_ERROR("[switch/memory] {} failed (result 0x{:X} = {:04}-{:04}) placing {} MB at guest 0x{:08X} "
               "({} MB placed so far, by {})",
               step, rc, 2000 + R_MODULE(rc), R_DESCRIPTION(rc), size >> 20, u64(first) * kPiece,
               g_placed_bytes >> 20, WayName(g_way));
}

// Maps `size` bytes of zeroed heap pages at piece `first`; false = nothing placed.
bool MapRun(size_t first, u64 size, Handle* out_handle, void** out_source) {
  void* source = std::aligned_alloc(0x1000, size);
  if (!source) {
    LogFailure("out of memory (aligned_alloc)", 0, first, size);
    return false;
  }
  std::memset(source, 0, size);  // freshly committed Xbox memory reads as zero (before mapping:
                                 // the heap pages are not reachable through `source` afterwards)
  const u64 dst = reinterpret_cast<u64>(g_window) + u64(first) * kPiece;
  Result rc = 0;
  if (g_way == Way::kProcessCode) {
    Handle self = envGetOwnProcessHandle();
    rc = svcMapProcessCodeMemory(self, dst, reinterpret_cast<u64>(source), size);
    if (R_FAILED(rc)) {
      LogFailure("svcMapProcessCodeMemory", rc, first, size);
    } else {
      rc = svcSetProcessMemoryPermission(self, dst, size, Perm_Rw);
      if (R_FAILED(rc)) {
        LogFailure("svcSetProcessMemoryPermission(RW)", rc, first, size);
        svcUnmapProcessCodeMemory(self, dst, reinterpret_cast<u64>(source), size);
      }
    }
  } else {
    Handle h = INVALID_HANDLE;
    rc = svcCreateCodeMemory(&h, source, size);
    if (R_FAILED(rc)) {
      LogFailure("svcCreateCodeMemory", rc, first, size);
    } else {
      rc = svcControlCodeMemory(h, CodeMapOperation_MapOwner, reinterpret_cast<void*>(dst), size, Perm_Rw);
      if (R_FAILED(rc)) {
        LogFailure("svcControlCodeMemory(MapOwner)", rc, first, size);
        svcCloseHandle(h);
      } else {
        *out_handle = h;
      }
    }
  }
  if (R_FAILED(rc)) {
    std::free(source);
    return false;
  }
  *out_source = source;
  return true;
}

// Places fresh, zeroed memory at pieces [first, first + count) (all currently empty).
bool PlaceRun(size_t first, size_t count) {
  PickWay();
  if (g_way == Way::kCodeMemory) {
    // As few objects as possible: widen the run to 64 MB-aligned bounds over empty pieces.
    while (first % kCodeMemoryBlock && !g_pieces[first - 1].placed) --first, ++count;
    while ((first + count) % kCodeMemoryBlock && first + count < kPieces && !g_pieces[first + count].placed) ++count;
  }
  const u64 size = u64(count) * kPiece;
  Handle h = INVALID_HANDLE;
  void* source = nullptr;
  bool ok = MapRun(first, size, &h, &source);
  if (!ok && g_way == Way::kProcessCode && !g_process_code_worked) {
    // The main way is refused outright (it never worked): use the fallback from now on.
    g_way = Way::kCodeMemory;
    REXLOG_WARN("[switch/memory] switching to {}", WayName(g_way));
    return PlaceRun(first, count);
  }
  if (!ok) return false;
  if (g_way == Way::kProcessCode) g_process_code_worked = true;
  for (size_t i = 0; i < count; ++i) g_pieces[first + i].placed = true;
  g_pieces[first].handle = h;
  g_pieces[first].source = source;
  g_pieces[first].size = size;
  g_placed_bytes += size;
  return true;
}

// Makes [p, p + length) usable: empty pieces in it are placed, runs of empty pieces at once.
bool Place(u8* p, size_t length) {
  size_t first = size_t((p - g_window) / kPiece);
  size_t last = size_t((p + length - 1 - g_window) / kPiece);
  size_t i = first;
  while (i <= last) {
    if (g_pieces[i].placed) {
      ++i;
      continue;
    }
    size_t run = i;
    while (run <= last && !g_pieces[run].placed) ++run;
    if (!PlaceRun(i, run - i)) return false;
    i = run;
  }
  return true;
}

}  // namespace

void* SwitchGuestWindow() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return ReserveWindow() ? g_window : nullptr;
}

size_t page_size() { return 0x1000; }
size_t allocation_granularity() { return 0x1000; }  // so the SDK adds no 0xE0000000 offset
bool IsWritableExecutableMemorySupported() { return false; }

void* AllocFixed(void* base_address, size_t length, AllocationType allocation_type, PageAccess access) {
  (void)access;
  if (!base_address) {  // ordinary host memory, outside the guest window
    size_t size = (length + 0xFFF) & ~size_t(0xFFF);
    void* p = std::aligned_alloc(0x1000, size);
    if (p) std::memset(p, 0, size);
    return p;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!InWindow(base_address, length)) return nullptr;
  if (allocation_type == AllocationType::kReserve) return base_address;  // the window is reserved
  return Place(static_cast<u8*>(base_address), length) ? base_address : nullptr;
}

bool DeallocFixed(void* base_address, size_t length, DeallocationType deallocation_type) {
  (void)length;
  g_unmap_generation.fetch_add(1, std::memory_order_release);
  if (InWindow(base_address)) return true;  // guest memory stays placed (like the views elsewhere)
  if (deallocation_type == DeallocationType::kRelease) std::free(base_address);
  return true;
}

bool Protect(void* base_address, size_t length, PageAccess access, PageAccess* out_old_access) {
  (void)base_address;
  (void)length;
  if (out_old_access) *out_old_access = PageAccess::kReadWrite;
  if (access == PageAccess::kNoAccess) g_unmap_generation.fetch_add(1, std::memory_order_release);
  return true;  // not emulated: placed memory stays read / write
}

uint32_t UnmapGeneration() { return g_unmap_generation.load(std::memory_order_acquire); }

bool QueryProtect(void* base_address, size_t& length, PageAccess& access_out) {
  std::lock_guard<std::mutex> lock(g_mutex);
  length = 0;
  access_out = PageAccess::kNoAccess;
  if (!InWindow(base_address)) {
    MemoryInfo info{};
    u32 page_info = 0;
    if (R_FAILED(svcQueryMemory(&info, &page_info, reinterpret_cast<u64>(base_address)))) return false;
    length = size_t(info.addr + info.size - reinterpret_cast<u64>(base_address));
    access_out = (info.perm & Perm_W) ? PageAccess::kReadWrite
                 : (info.perm & Perm_R) ? PageAccess::kReadOnly
                                        : PageAccess::kNoAccess;
    return true;
  }
  // From the address to the end of the run of pieces with the same state.
  auto p = static_cast<u8*>(base_address);
  size_t i = size_t((p - g_window) / kPiece);
  bool placed = g_pieces[i].placed;
  size_t end = i + 1;
  while (end < kPieces && g_pieces[end].placed == placed) ++end;
  length = size_t(g_window + u64(end) * kPiece - p);
  access_out = placed ? PageAccess::kReadWrite : PageAccess::kNoAccess;
  return true;
}

FileMappingHandle CreateFileMappingHandle(const std::filesystem::path& path, size_t length, PageAccess access,
                                          bool commit) {
  (void)path;
  (void)length;
  (void)access;
  (void)commit;
  std::lock_guard<std::mutex> lock(g_mutex);
  return ReserveWindow() ? FileMappingHandle(1) : kFileMappingHandleInvalid;
}

void CloseFileMappingHandle(FileMappingHandle handle, const std::filesystem::path& path) {
  (void)handle;
  (void)path;
}

// Views are carved out of the window; their memory comes when committed.
void* MapFileView(FileMappingHandle handle, void* base_address, size_t length, PageAccess access,
                  size_t file_offset) {
  (void)handle;
  (void)access;
  (void)file_offset;
  return InWindow(base_address, length) ? base_address : nullptr;
}

bool UnmapFileView(FileMappingHandle handle, void* base_address, size_t length) {
  (void)handle;
  (void)base_address;
  (void)length;
  return true;
}

// ---- files "mapped" into memory: read into a buffer (written back on Close for read / write) ----
namespace {
class SwitchMappedMemory : public MappedMemory {
 public:
  SwitchMappedMemory(std::filesystem::path path, std::vector<u8> buffer, size_t offset, bool writable)
      : MappedMemory(nullptr, 0), path_(std::move(path)), buffer_(std::move(buffer)), offset_(offset),
        writable_(writable) {
    data_ = buffer_.data();
    size_ = buffer_.size();
  }
  ~SwitchMappedMemory() override { Close(0); }
  void Close(uint64_t truncate_size) override {
    if (closed_) return;
    closed_ = true;
    Flush();
    if (writable_ && truncate_size) std::filesystem::resize_file(path_, truncate_size);
  }
  void Flush() override {
    if (!writable_ || closed_written_) return;
    if (FILE* f = std::fopen(path_.string().c_str(), "r+b")) {
      std::fseek(f, long(offset_), SEEK_SET);
      std::fwrite(buffer_.data(), 1, buffer_.size(), f);
      std::fclose(f);
    }
  }

 private:
  std::filesystem::path path_;
  std::vector<u8> buffer_;
  size_t offset_;
  bool writable_;
  bool closed_ = false;
  bool closed_written_ = false;
};
}  // namespace

std::unique_ptr<MappedMemory> MappedMemory::Open(const std::filesystem::path& path, Mode mode, size_t offset,
                                                 size_t length) {
  FILE* f = std::fopen(path.string().c_str(), mode == Mode::kRead ? "rb" : "r+b");
  if (!f) return nullptr;
  std::fseek(f, 0, SEEK_END);
  size_t file_size = size_t(std::ftell(f));
  if (offset > file_size) {
    std::fclose(f);
    return nullptr;
  }
  if (!length) length = file_size - offset;
  std::vector<u8> buffer(length);
  std::fseek(f, long(offset), SEEK_SET);
  size_t got = std::fread(buffer.data(), 1, length, f);
  std::fclose(f);
  buffer.resize(got);
  return std::make_unique<SwitchMappedMemory>(path, std::move(buffer), offset, mode != Mode::kRead);
}

std::unique_ptr<ChunkedMappedMemoryWriter> ChunkedMappedMemoryWriter::Open(const std::filesystem::path&,
                                                                           size_t, bool) {
  return nullptr;  // only used for trace dumps
}

}  // namespace rex::memory

// ---- no dynamic libraries on the Switch ----
namespace rex::platform {
bool DynamicLibrary::Load(const std::filesystem::path& path, SymbolResolution mode) {
  (void)path;
  (void)mode;
  return false;
}
void DynamicLibrary::Close() {}
DynamicLibrary::~DynamicLibrary() = default;
DynamicLibrary::DynamicLibrary(DynamicLibrary&& other) noexcept : handle_(other.handle_) { other.handle_ = nullptr; }
DynamicLibrary& DynamicLibrary::operator=(DynamicLibrary&& other) noexcept {
  std::swap(handle_, other.handle_);
  return *this;
}
void* DynamicLibrary::GetRawSymbol(const char* name) const {
  (void)name;
  return nullptr;
}
}  // namespace rex::platform
