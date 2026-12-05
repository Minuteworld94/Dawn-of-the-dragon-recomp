// SpyroNX-Setup.exe - gets the game ready for the Switch port (test 14, WORK_LOG 167).
//
// Drop the game's Xbox 360 disc image (.iso) on this program, or start it and pick the .iso. It
// checks that the disc is the version SpyroNX was made from (default.xex, as the PC launcher does),
// unpacks the game into "SD card\switch\SpyroRecomp\game" next to this program and puts spyronx.nro
// beside it. The game's shaders for the Switch's GPU are inside spyronx.nro, so nothing else is
// needed. Then the player copies what is in "SD card" to the Switch's SD card.
// Our own code only (Win32 + iso_unpack.cpp); static C runtime so it runs on any Windows 10/11 PC.

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "iso_unpack.h"

namespace fs = std::filesystem;
using spyro::switch_app::FindIso;
using spyro::switch_app::IsIsoName;
using spyro::switch_app::IsoGameBytes;
using spyro::switch_app::ReadIsoFile;
using spyro::switch_app::UnpackIso;

namespace {

constexpr wchar_t kTitle[] = L"SpyroNX Setup - Spyro: Dawn of the Dragon for Switch";
// SHA-256 of Default.xex of "Legend of Spyro, The - Dawn of the Dragon (USA, Europe)" (Xbox 360),
// the executable SpyroNX was recompiled from (same as project\launcher\launcher.cpp).
constexpr char kXexSha256[] = "7C9C893065E7490295230EA2DC06E67C0D90DF451F6295CA699843BCB0A51171";

fs::path g_dir;  // this program's folder
// Test switch: environment variable SPYRONX_SETUP_TEST_LOG=<file> - every message goes to that file
// (UTF-8) instead of a box, a question takes its default button, the folder is not opened.
fs::path g_test_log;

std::wstring Wide(const std::string& utf8) {
  if (utf8.empty()) return {};
  std::wstring w(MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), w.data(), int(w.size()));
  return w;
}

int Message(const std::wstring& text, UINT flags = MB_OK | MB_ICONINFORMATION) {
  if (g_test_log.empty()) return MessageBoxW(nullptr, text.c_str(), kTitle, flags);
  const int answer = (flags & MB_YESNO) ? ((flags & MB_DEFBUTTON2) ? IDNO : IDYES) : IDOK;
  FILE* f = nullptr;
  if (_wfopen_s(&f, g_test_log.c_str(), L"ab") == 0 && f) {
    std::string utf8(WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), utf8.data(), int(utf8.size()), nullptr, nullptr);
    std::fprintf(f, "--- message%s:\n%s\n", (flags & MB_YESNO) ? (answer == IDYES ? " (answered yes)" : " (answered no)") : "",
                 utf8.c_str());
    std::fclose(f);
  }
  return answer;
}

void Error(const std::wstring& text) { Message(text, MB_OK | MB_ICONERROR); }

bool HasXex(const fs::path& folder) {
  std::error_code ec;
  return fs::is_regular_file(folder / L"default.xex", ec);
}

// Upper-case hex SHA-256 ("" on failure).
std::string Sha256(const std::vector<uint8_t>& data) {
  std::string hex;
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  uint8_t digest[32];
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
      BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0 &&
      BCryptHashData(hash, const_cast<PUCHAR>(data.data()), ULONG(data.size()), 0) == 0 &&
      BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
    static const char kHex[] = "0123456789ABCDEF";
    for (uint8_t b : digest) {
      hex += kHex[b >> 4];
      hex += kHex[b & 15];
    }
  }
  if (hash) BCryptDestroyHash(hash);
  if (alg) BCryptCloseAlgorithmProvider(alg, 0);
  return hex;
}

// ---- progress window --------------------------------------------------------------------------
struct Progress {
  HWND window = nullptr, label = nullptr, bar = nullptr;
  bool cancelled = false;
  ULONGLONG start = 0, last = 0;

  static LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_CLOSE) {
      auto* self = reinterpret_cast<Progress*>(GetWindowLongPtrW(h, GWLP_USERDATA));
      if (self && MessageBoxW(h, L"Stop unpacking the game?", kTitle, MB_YESNO | MB_ICONQUESTION) == IDYES)
        self->cancelled = true;
      return 0;
    }
    return DefWindowProcW(h, msg, w, l);
  }

  void Open() {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"SpyroNXSetupProgress";
    RegisterClassW(&wc);
    RECT r{0, 0, 480, 120};
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
    const int w = r.right - r.left, h = r.bottom - r.top;
    window = CreateWindowW(wc.lpszClassName, kTitle, WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                           (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h,
                           nullptr, nullptr, wc.hInstance, nullptr);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    label = CreateWindowW(L"STATIC", L"Unpacking the game...", WS_CHILD | WS_VISIBLE, 20, 16, 440, 48, window,
                          nullptr, wc.hInstance, nullptr);
    SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    bar = CreateWindowW(PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE, 20, 76, 440, 22, window, nullptr,
                        wc.hInstance, nullptr);
    SendMessageW(bar, PBM_SETRANGE32, 0, 1000);
    start = GetTickCount64();
    Pump();
  }

  bool Update(uint64_t done, uint64_t total) {
    const ULONGLONG now = GetTickCount64();
    if (now - last >= 200 || done >= total) {
      last = now;
      SendMessageW(bar, PBM_SETPOS, total ? int(done * 1000 / total) : 0, 0);
      wchar_t text[200];
      const double secs = double(now - start) / 1000.0;
      if (secs > 2 && done)
        swprintf(text, 200, L"Unpacking the game from the disc image...\n%.1f of %.1f GB - about %d min left",
                 double(done) / 1e9, double(total) / 1e9, int(double(total - done) / (double(done) / secs) / 60) + 1);
      else
        swprintf(text, 200, L"Unpacking the game from the disc image...\n%.1f of %.1f GB", double(done) / 1e9,
                 double(total) / 1e9);
      SetWindowTextW(label, text);
    }
    Pump();
    return !cancelled;
  }

  void Pump() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }

  void Close() {
    if (window) DestroyWindow(window);
    window = nullptr;
  }
};

// ---- picking the disc image --------------------------------------------------------------------
fs::path AskForIso() {
  fs::path result;
  IFileOpenDialog* dialog = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
    return result;
  COMDLG_FILTERSPEC types[] = {{L"Xbox 360 disc image (.iso)", L"*.iso;*.iso.001"}, {L"All files", L"*.*"}};
  dialog->SetFileTypes(2, types);
  dialog->SetTitle(L"Select your Spyro: Dawn of the Dragon disc image (.iso)");
  IShellItem* item = nullptr;
  if (SUCCEEDED(dialog->Show(nullptr)) && SUCCEEDED(dialog->GetResult(&item))) {
    PWSTR path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
      result = path;
      CoTaskMemFree(path);
    }
    item->Release();
  }
  dialog->Release();
  return result;
}

int Run() {
  const fs::path nro = g_dir / L"spyronx.nro";
  std::error_code ec;
  if (!fs::is_regular_file(nro, ec)) {
    Error(L"spyronx.nro is missing - it has to be in the same folder as SpyroNX-Setup.exe.\n\n"
          L"Unzip the whole download first, then run SpyroNX-Setup.exe again.");
    return 1;
  }

  // 1. The disc image: dropped on this program, next to it, or picked.
  fs::path iso;
  int argc = 0;
  if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
    for (int i = 1; i < argc && iso.empty(); ++i)
      if (IsIsoName(argv[i])) iso = argv[i];
    if (iso.empty() && argc > 1) {
      Error(std::wstring(L"That is not a disc image (.iso):\n") + argv[1] +
            L"\n\nDrop the game's .iso file on SpyroNX-Setup.exe.");
      LocalFree(argv);
      return 1;
    }
    LocalFree(argv);
  }
  if (iso.empty()) iso = FindIso(g_dir);
  if (iso.empty()) {
    Message(L"This gets Spyro: Dawn of the Dragon ready for your Switch.\n\n"
            L"Please select your copy of the game: its Xbox 360 disc image (.iso).\n"
            L"(Next time you can also just drop the .iso on SpyroNX-Setup.exe.)");
    iso = AskForIso();
    if (iso.empty()) return 0;
    if (!IsIsoName(iso)) {
      Error(L"That is not a disc image (.iso):\n" + iso.wstring());
      return 1;
    }
  }

  // 2. The right version? SpyroNX is the game's code recompiled from one exact default.xex.
  std::vector<uint8_t> xex;
  if (std::string err = ReadIsoFile(iso, "default.xex", xex); !err.empty()) {
    Error(L"This disc image can't be used:\n" + iso.wstring() + L"\n\n" + Wide(err));
    return 1;
  }
  if (Sha256(xex) != kXexSha256 &&
      Message(L"This disc is not the version SpyroNX was made from (the USA/Europe disc, \"The Legend of Spyro: "
              L"Dawn of the Dragon (USA, Europe)\").\n\nOther versions will most likely not work. Continue anyway?",
              MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
    return 0;

  // 3. Unpack into "SD card\switch\SpyroRecomp\game" (asking first if it is already there).
  const fs::path sd = g_dir / L"SD card", home = sd / L"switch" / L"SpyroRecomp", game = home / L"game";
  bool unpack = true;
  if (HasXex(game))
    unpack = Message(L"The game is already unpacked here:\n" + game.wstring() + L"\n\nUnpack it again and replace it?",
                     MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
  if (unpack) {
    fs::create_directories(home, ec);
    ULARGE_INTEGER free_bytes{};
    if (!GetDiskFreeSpaceExW(g_dir.c_str(), &free_bytes, nullptr, nullptr)) free_bytes.QuadPart = 0;
    Progress progress;
    progress.Open();
    const std::string err = UnpackIso(iso, game, free_bytes.QuadPart,
                                      [&](uint64_t done, uint64_t total) { return progress.Update(done, total); });
    progress.Close();
    if (err == "stopped") return 0;
    if (!err.empty()) {
      Error(L"Unpacking the game failed:\n" + Wide(err));
      return 1;
    }
  }

  // 4. The app itself next to it (the shaders are inside it).
  if (!CopyFileW(nro.c_str(), (home / L"spyronx.nro").c_str(), FALSE)) {
    Error(L"Could not copy spyronx.nro to\n" + home.wstring());
    return 1;
  }

  // 5. What to do now.
  wchar_t size[32];
  const uint64_t bytes = IsoGameBytes(iso);
  swprintf(size, 32, L"%.1f GB", double(bytes + fs::file_size(nro, ec)) / 1e9);
  if (g_test_log.empty()) ShellExecuteW(nullptr, L"open", sd.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  Message(L"Done! Everything for your Switch is in this folder (it opens now):\n" + sd.wstring() +
          L"\n\n"
          L"1. Copy the \"switch\" folder from inside \"SD card\" to the top of your Switch's SD card "
          L"(if Windows asks, say yes to merging the folders). You then have:\n"
          L"      SD card:\\switch\\SpyroRecomp\\spyronx.nro\n"
          L"      SD card:\\switch\\SpyroRecomp\\game\\\n"
          L"   That is " + std::wstring(size) + L" to copy.\n\n"
          L"2. On the Switch: hold R while starting any game, then pick SpyroNX in the Homebrew Menu.\n\n"
          L"Afterwards you can delete the \"SD card\" folder from this PC (and the .iso, if you like).");
  return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  std::wstring self(32768, L'\0');
  self.resize(GetModuleFileNameW(nullptr, self.data(), DWORD(self.size())));
  g_dir = fs::path(self).parent_path();
  wchar_t log[MAX_PATH];
  if (DWORD n = GetEnvironmentVariableW(L"SPYRONX_SETUP_TEST_LOG", log, MAX_PATH); n && n < MAX_PATH) g_test_log = log;
  const int rc = Run();
  CoUninitialize();
  return rc;
}
