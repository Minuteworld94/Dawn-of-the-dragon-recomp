#include "iso_unpack.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#if defined(_WIN32)
#define SPYRO_FSEEK _fseeki64
#define SPYRO_FTELL _ftelli64
#else
#define SPYRO_FSEEK fseeko
#define SPYRO_FTELL ftello
#endif

namespace fs = std::filesystem;

namespace spyro::switch_app {
namespace {

constexpr uint64_t kSector = 2048;
constexpr size_t kChunk = 4u << 20;

// Paths stay in the system's own form (wide on Windows: any characters work).
FILE* OpenFile(const fs::path& p, bool write) {
#if defined(_WIN32)
  FILE* f = nullptr;
  return _wfopen_s(&f, p.c_str(), write ? L"wb" : L"rb") == 0 ? f : nullptr;
#else
  return std::fopen(p.c_str(), write ? "wb" : "rb");
#endif
}

// For messages: UTF-8.
std::string Show(const fs::path& p) {
  const std::u8string s = p.u8string();
  return std::string(s.begin(), s.end());
}

// Lower-case ASCII of a name (anything else becomes '?'): enough to compare ".iso" or "default.xex".
std::string Lower(const fs::path& p) {
  std::string out;
  for (auto c : p.native()) out += (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : (c > 0 && c < 128) ? char(c) : '?';
  return out;
}

bool EndsWith(const std::string& s, const char* tail) {
  const size_t n = std::strlen(tail);
  return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// One file, or numbered parts (.001, .002, ...) read as one.
class DiscFile {
 public:
  ~DiscFile() {
    for (Part& p : parts_) std::fclose(p.f);
  }
  bool Open(const fs::path& path) {
    if (!EndsWith(Lower(path.filename()), ".001")) return AddPart(path);
    fs::path base = path;
    base.replace_extension();  // name.iso
    for (int i = 1; i < 1000; ++i) {
      char ext[8];
      std::snprintf(ext, sizeof(ext), ".%03d", i);
      fs::path part = base;
      part += ext;
      if (!AddPart(part)) break;
    }
    return !parts_.empty();
  }
  bool Read(uint64_t offset, void* out, size_t size) const {
    auto* o = static_cast<uint8_t*>(out);
    for (const Part& p : parts_) {
      if (!size) break;
      if (offset >= p.start + p.size) continue;
      const uint64_t in = offset - p.start;  // the parts before ended at p.start
      const size_t n = size_t(std::min<uint64_t>(size, p.size - in));
      if (SPYRO_FSEEK(p.f, int64_t(in), SEEK_SET) != 0 || std::fread(o, 1, n, p.f) != n) return false;
      o += n;
      offset += n;
      size -= n;
    }
    return size == 0;
  }

 private:
  struct Part {
    FILE* f;
    uint64_t start, size;
  };
  bool AddPart(const fs::path& path) {
    FILE* f = OpenFile(path, false);
    if (!f) return false;
    std::setvbuf(f, nullptr, _IONBF, 0);  // big reads go straight to the disk
    int64_t size = -1;
    if (SPYRO_FSEEK(f, 0, SEEK_END) == 0) size = SPYRO_FTELL(f);
    if (size <= 0) {
      std::fclose(f);
      return false;
    }
    parts_.push_back({f, total_, uint64_t(size)});
    total_ += uint64_t(size);
    return true;
  }
  std::vector<Part> parts_;
  uint64_t total_ = 0;
};

// Xbox 360 disc image (XDVDFS): the game partition starts at one of a few offsets (a full disc
// image, or a game-partition-only "XISO"); its sector 32 holds "MICROSOFT*XBOX*MEDIA", the root
// directory's sector and size. A directory is a binary tree of entries {u16 left, u16 right (in
// 4-byte units), u32 sector, u32 size, u8 attributes (0x10 = folder), u8 name length, name}.
struct IsoEntry {
  std::string name;
  uint32_t sector = 0, size = 0;
  bool folder = false;
};

struct Iso {
  DiscFile file;
  uint64_t base = 0;
  uint32_t root_sector = 0, root_size = 0;

  bool Open(const fs::path& path) {
    if (!file.Open(path)) return false;
    for (uint64_t b : {0x0ull, 0xFD90000ull, 0x89D80000ull, 0x2080000ull}) {
      uint8_t v[28];
      if (file.Read(b + 32 * kSector, v, sizeof(v)) && std::memcmp(v, "MICROSOFT*XBOX*MEDIA", 20) == 0) {
        base = b;
        std::memcpy(&root_sector, v + 20, 4);
        std::memcpy(&root_size, v + 24, 4);
        return true;
      }
    }
    return false;
  }
  bool ReadFolder(uint32_t sector, uint32_t size, std::vector<IsoEntry>& out) const {
    if (!size) return true;
    if (size > (64u << 20)) return false;
    std::vector<uint8_t> t(size);
    if (!file.Read(base + uint64_t(sector) * kSector, t.data(), size)) return false;
    auto u16 = [&](uint32_t o) { return uint16_t(t[o] | t[o + 1] << 8); };
    auto u32 = [&](uint32_t o) { return uint32_t(t[o] | t[o + 1] << 8 | t[o + 2] << 16 | uint32_t(t[o + 3]) << 24); };
    std::vector<uint32_t> todo{0};
    for (size_t steps = 0; !todo.empty() && steps < size; ++steps) {
      const uint32_t o = todo.back();
      todo.pop_back();
      if (o + 14 > size) continue;
      const uint16_t left = u16(o), right = u16(o + 2);
      if (left == 0xFFFF && right == 0xFFFF) continue;  // padding: empty folder
      const uint8_t len = t[o + 13];
      if (!len || o + 14 + len > size) continue;
      out.push_back({std::string(reinterpret_cast<const char*>(&t[o + 14]), len), u32(o + 4), u32(o + 8),
                     (t[o + 12] & 0x10) != 0});
      if (left) todo.push_back(uint32_t(left) * 4);
      if (right) todo.push_back(uint32_t(right) * 4);
    }
    return true;
  }
};

bool SafeName(const std::string& n) {
  return n != "." && n != ".." && n.find_first_of("/\\:*?\"<>|") == std::string::npos;
}

bool CountBytes(const Iso& iso, uint32_t sector, uint32_t size, uint64_t& total, int depth = 0) {
  std::vector<IsoEntry> entries;
  if (depth > 32 || !iso.ReadFolder(sector, size, entries)) return false;
  for (const IsoEntry& e : entries) {
    if (depth == 0 && e.name == "$SystemUpdate") continue;  // the console's system update: not needed
    if (e.folder) {
      if (!CountBytes(iso, e.sector, e.size, total, depth + 1)) return false;
    } else {
      total += e.size;
    }
  }
  return true;
}

class Copier {
 public:
  Copier(const Iso& iso, const std::function<bool(uint64_t, uint64_t)>& progress, uint64_t total)
      : iso_(iso), progress_(progress), total_(total), buf_(new uint8_t[kChunk]) {}

  bool Folder(uint32_t sector, uint32_t size, const fs::path& to, int depth) {
    std::vector<IsoEntry> entries;
    if (depth > 32 || !iso_.ReadFolder(sector, size, entries)) return Fail("a folder in the disc image could not be read");
    std::error_code ec;
    fs::create_directories(to, ec);
    if (ec) return Fail("could not make the folder " + Show(to));
    for (const IsoEntry& e : entries) {
      if (depth == 0 && e.name == "$SystemUpdate") continue;
      if (!SafeName(e.name)) return Fail("the disc image has a bad file name");
      const fs::path dest = to / fs::path(std::u8string(e.name.begin(), e.name.end()));
      if (e.folder) {
        if (!Folder(e.sector, e.size, dest, depth + 1)) return false;
        continue;
      }
      FILE* out = OpenFile(dest, true);
      if (!out) return Fail("could not create " + Show(dest));
      std::setvbuf(out, nullptr, _IONBF, 0);
      uint64_t at = iso_.base + uint64_t(e.sector) * kSector;
      bool ok = true;
      for (uint32_t left = e.size; left && ok;) {
        const size_t n = std::min<size_t>(left, kChunk);
        if (!iso_.file.Read(at, buf_.get(), n)) {
          ok = Fail("reading the disc image failed (damaged or incomplete file?)");
        } else if (std::fwrite(buf_.get(), 1, n, out) != n) {
          ok = Fail("writing the game's files failed (disk full?)");
        } else {
          at += n;
          left -= uint32_t(n);
          done_ += n;
          if (!progress_(done_, total_)) ok = Fail("stopped");
        }
      }
      if (std::fclose(out) != 0 && ok) ok = Fail("writing the game's files failed (disk full?)");
      if (!ok) return false;
    }
    return true;
  }
  const std::string& error() const { return error_; }

 private:
  bool Fail(const std::string& why) {
    if (error_.empty()) error_ = why;
    return false;
  }
  const Iso& iso_;
  const std::function<bool(uint64_t, uint64_t)>& progress_;
  uint64_t total_ = 0, done_ = 0;
  std::unique_ptr<uint8_t[]> buf_;
  std::string error_;
};

}  // namespace

bool IsIsoName(const fs::path& path) {
  const std::string n = Lower(path.filename());
  return EndsWith(n, ".iso") || EndsWith(n, ".iso.001");
}

fs::path FindIso(const fs::path& dir) {
  std::error_code ec;
  fs::path split;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = Lower(it->path().filename());
    if (EndsWith(name, ".iso")) return it->path();
    if (EndsWith(name, ".iso.001") && split.empty()) split = it->path();
  }
  return split;
}

std::string ReadIsoFile(const fs::path& iso_path, const std::string& name, std::vector<uint8_t>& out) {
  Iso iso;
  if (!iso.Open(iso_path)) return "this is not an Xbox 360 game disc image (or it can't be opened)";
  std::vector<IsoEntry> entries;
  if (!iso.ReadFolder(iso.root_sector, iso.root_size, entries)) return "the disc image could not be read";
  for (const IsoEntry& e : entries) {
    if (e.folder || Lower(fs::path(std::u8string(e.name.begin(), e.name.end()))) != Lower(fs::path(name))) continue;
    if (e.size > (256u << 20)) return name + " in the disc image is too big";
    out.resize(e.size);
    if (!iso.file.Read(iso.base + uint64_t(e.sector) * kSector, out.data(), e.size)) return "the disc image could not be read";
    return "";
  }
  return "the disc image has no " + name + " - is it the game's disc?";
}

uint64_t IsoGameBytes(const fs::path& iso_path) {
  Iso iso;
  uint64_t total = 0;
  return iso.Open(iso_path) && CountBytes(iso, iso.root_sector, iso.root_size, total) ? total : 0;
}

std::string UnpackIso(const fs::path& iso_path, const fs::path& target, uint64_t free_bytes,
                      const std::function<bool(uint64_t, uint64_t)>& progress) {
  Iso iso;
  if (!iso.Open(iso_path)) return "this is not an Xbox 360 game disc image (or it can't be opened):\n" + Show(iso_path);
  uint64_t total = 0;
  if (!CountBytes(iso, iso.root_sector, iso.root_size, total))
    return "the disc image could not be read (damaged or incomplete file?)";
  if (free_bytes && free_bytes < total + (256ull << 20)) {
    char text[200];
    std::snprintf(text, sizeof(text), "not enough free disk space: unpacking needs %.1f GB, %.1f GB free",
                  double(total) / 1e9, double(free_bytes) / 1e9);
    return text;
  }
  std::error_code ec;
  fs::path partial = target;
  partial += ".partial";
  fs::remove_all(partial, ec);  // an earlier unpack that did not finish
  Copier c(iso, progress, total);
  if (!c.Folder(iso.root_sector, iso.root_size, partial, 0)) {
    fs::remove_all(partial, ec);
    return c.error();
  }
  fs::remove_all(target, ec);
  fs::rename(partial, target, ec);
  if (ec) return "could not rename " + Show(partial) + " to " + Show(target);
  return "";
}

}  // namespace spyro::switch_app
