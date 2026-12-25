// Windows clipboard backend (Windows 7 SP1 compatible): CF_UNICODETEXT,
// images (registered "PNG" format + CF_DIB) and zero-RAM streaming Explorer
// file copies (CF_HDROP). Automatically re-attaches to Default desktop when
// running as LocalSystem service after pre-logon boot, and writes received
// files into the active console user's private %LOCALAPPDATA%\Temp instead
// of world-writable C:\Users\Public.
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <userenv.h>
#include <wtsapi32.h>
#include "Clipboard.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <climits>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

namespace osyn {
namespace {

constexpr uint64_t kMaxDibImageBytes = 256ULL * 1024ULL * 1024ULL;
constexpr LONG kMaxDibDimension = 32768;

std::wstring utf8ToWide(const std::string& s) {
  if (s.empty() || s.size() > size_t(INT_MAX)) return L"";
  int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  if (need <= 0) return L"";
  std::wstring out(size_t(need), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &out[0], need);
  return out;
}

std::string wideToUtf8(const wchar_t* w, size_t n) {
  if (!w || n == 0 || n > size_t(INT_MAX)) return "";
  int need = WideCharToMultiByte(CP_UTF8, 0, w, int(n), nullptr, 0, nullptr, nullptr);
  if (need <= 0) return "";
  std::string out(size_t(need), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, int(n), &out[0], need, nullptr, nullptr);
  return out;
}

struct ClipboardGuard {
  bool open = false;
  explicit ClipboardGuard(bool isOpen) : open(isOpen) {}
  ~ClipboardGuard() { if (open) CloseClipboard(); }
  ClipboardGuard(const ClipboardGuard&) = delete;
  ClipboardGuard& operator=(const ClipboardGuard&) = delete;
};

struct GlobalLockGuard {
  HANDLE h = nullptr;
  const void* ptr = nullptr;
  explicit GlobalLockGuard(HANDLE handle) : h(handle) {
    if (h) ptr = GlobalLock(h);
  }
  ~GlobalLockGuard() {
    if (ptr && h) GlobalUnlock(h);
  }
  GlobalLockGuard(const GlobalLockGuard&) = delete;
  GlobalLockGuard& operator=(const GlobalLockGuard&) = delete;
};

HGLOBAL globalFromBytes(const void* data, size_t n) {
  HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n ? n : 1);
  if (!h) return nullptr;
  void* p = GlobalLock(h);
  if (!p) { GlobalFree(h); return nullptr; }
  if (n) std::memcpy(p, data, n);
  GlobalUnlock(h);
  return h;
}

bool bytesFromGlobal(HANDLE h, size_t maxBytes, std::vector<uint8_t>& out, bool& tooLarge) {
  tooLarge = false;
  if (!h) return false;
  SIZE_T n = GlobalSize(h);
  if (n == 0) return false;
  if (n > maxBytes) {
    tooLarge = true;
    return false;
  }
  GlobalLockGuard lk(h);
  if (!lk.ptr) return false;
  out.assign(static_cast<const uint8_t*>(lk.ptr), static_cast<const uint8_t*>(lk.ptr) + n);
  return true;
}

struct DropFilesHeader {
  DWORD pFiles;
  POINT pt;
  BOOL fNC;
  BOOL fWide;
};

struct GdiplusStartupInputX {
  UINT32 GdiplusVersion;
  void* DebugEventCallback;
  BOOL SuppressBackgroundThread;
  BOOL SuppressExternalCodecs;
};
using FnStartup = int(WINAPI*)(ULONG_PTR*, const GdiplusStartupInputX*, void*);
using FnShutdown = void(WINAPI*)(ULONG_PTR);
using FnCreateBitmapFromStream = int(WINAPI*)(IStream*, void**);
using FnSaveImageToStream = int(WINAPI*)(void*, IStream*, const CLSID*, const void*);
using FnCreateHBITMAPFromBitmap = int(WINAPI*)(void*, HBITMAP*, DWORD);
using FnDisposeImage = int(WINAPI*)(void*);

const CLSID kPngEncoder = {0x557CF406, 0x1A04, 0x11D3, {0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E}};

HMODULE loadSystemGdiplus() {
  HMODULE mod = LoadLibraryExW(L"gdiplus.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (mod) return mod;
  // Fallback for Windows 7 without KB2533623: resolve explicit System32 absolute path.
  wchar_t sysDir[MAX_PATH] = {};
  UINT n = GetSystemDirectoryW(sysDir, MAX_PATH);
  if (n > 0 && n < MAX_PATH - 16) {
    std::wstring full = std::wstring(sysDir, n) + L"\\gdiplus.dll";
    mod = LoadLibraryExW(full.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  }
  return mod;
}

struct Gdiplus {
  HMODULE dll = nullptr;
  ULONG_PTR token = 0;
  bool ok = false;
  FnShutdown shutdown = nullptr;
  FnCreateBitmapFromStream fromStream = nullptr;
  FnSaveImageToStream save = nullptr;
  FnCreateHBITMAPFromBitmap toHbitmap = nullptr;
  FnDisposeImage dispose = nullptr;

  bool init() {
    if (ok) return true;
    if (dll) return false;
    dll = loadSystemGdiplus();
    if (!dll) return false;
    auto startup = reinterpret_cast<FnStartup>(reinterpret_cast<void*>(GetProcAddress(dll, "GdiplusStartup")));
    shutdown = reinterpret_cast<FnShutdown>(reinterpret_cast<void*>(GetProcAddress(dll, "GdiplusShutdown")));
    fromStream = reinterpret_cast<FnCreateBitmapFromStream>(reinterpret_cast<void*>(GetProcAddress(dll, "GdipCreateBitmapFromStream")));
    save = reinterpret_cast<FnSaveImageToStream>(reinterpret_cast<void*>(GetProcAddress(dll, "GdipSaveImageToStream")));
    toHbitmap = reinterpret_cast<FnCreateHBITMAPFromBitmap>(reinterpret_cast<void*>(GetProcAddress(dll, "GdipCreateHBITMAPFromBitmap")));
    dispose = reinterpret_cast<FnDisposeImage>(reinterpret_cast<void*>(GetProcAddress(dll, "GdipDisposeImage")));
    if (!startup || !shutdown || !fromStream || !save || !toHbitmap || !dispose) return false;
    GdiplusStartupInputX in{1, nullptr, FALSE, FALSE};
    ok = startup(&token, &in, nullptr) == 0;
    return ok;
  }
  void term() {
    if (ok && shutdown) shutdown(token);
    ok = false;
    // Intentionally keep gdiplus.dll mapped rather than calling FreeLibrary on a
    // worker thread right after GdiplusShutdown (known Win7 GDI+ unload race).
  }
};

IStream* streamFromBytes(const std::vector<uint8_t>& b) {
  HGLOBAL h = globalFromBytes(b.data(), b.size());
  if (!h) return nullptr;
  IStream* s = nullptr;
  if (CreateStreamOnHGlobal(h, TRUE, &s) != S_OK) { GlobalFree(h); return nullptr; }
  return s;
}

bool bytesFromStream(IStream* s, size_t maxBytes, std::vector<uint8_t>& out) {
  HGLOBAL h = nullptr;
  if (GetHGlobalFromStream(s, &h) != S_OK) return false;
  STATSTG st{};
  if (s->Stat(&st, STATFLAG_NONAME) != S_OK) return false;
  if (st.cbSize.QuadPart > maxBytes) return false;
  size_t n = size_t(st.cbSize.QuadPart);
  GlobalLockGuard lk(h);
  if (!lk.ptr) return false;
  out.assign(static_cast<const uint8_t*>(lk.ptr), static_cast<const uint8_t*>(lk.ptr) + n);
  return true;
}

bool dibToBmpFile(const std::vector<uint8_t>& dib, std::vector<uint8_t>& bmp) {
  if (dib.size() < sizeof(BITMAPINFOHEADER)) return false;
  uint64_t totalFileSize = 14ULL + uint64_t(dib.size());
  if (totalFileSize > 0xFFFFFFFFULL) return false;
  BITMAPINFOHEADER bih;
  std::memcpy(&bih, dib.data(), sizeof(bih));
  if (bih.biSize < sizeof(BITMAPINFOHEADER) || bih.biSize > dib.size()) return false;
  uint64_t colors = 0;
  if (bih.biClrUsed != 0) {
    if (bih.biClrUsed > 256) return false;
    colors = bih.biClrUsed;
  } else if (bih.biBitCount >= 1 && bih.biBitCount <= 8) {
    colors = uint64_t(1) << bih.biBitCount;
  }
  uint64_t masks = 0;
  if (bih.biSize == sizeof(BITMAPINFOHEADER)) {
    if (bih.biCompression == BI_BITFIELDS) masks = 12;
    else if (bih.biCompression == 6) masks = 16;
  }
  uint64_t off = 14ULL + uint64_t(bih.biSize) + masks + colors * 4ULL;
  if (off > totalFileSize) return false;
  bmp.clear();
  bmp.reserve(size_t(totalFileSize));
  auto put16 = [&](uint16_t v) { bmp.push_back(uint8_t(v)); bmp.push_back(uint8_t(v >> 8)); };
  auto put32 = [&](uint32_t v) { put16(uint16_t(v)); put16(uint16_t(v >> 16)); };
  bmp.push_back('B'); bmp.push_back('M');
  put32(uint32_t(totalFileSize));
  put16(0); put16(0);
  put32(uint32_t(off));
  bmp.insert(bmp.end(), dib.begin(), dib.end());
  return true;
}

bool looksLikePng(const std::vector<uint8_t>& b) {
  return b.size() > 8 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G';
}
bool looksLikeBmp(const std::vector<uint8_t>& b) {
  return b.size() > 14 + sizeof(BITMAPINFOHEADER) && b[0] == 'B' && b[1] == 'M';
}

bool isRunningAsSystem() {
  static const bool cached = []() {
    bool isSys = false;
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
      BYTE buf[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)] = {};
      DWORD len = 0;
      if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len)) {
        auto* tu = reinterpret_cast<TOKEN_USER*>(buf);
        if (IsWellKnownSid(tu->User.Sid, WinLocalSystemSid)) isSys = true;
      }
      CloseHandle(tok);
    }
    return isSys;
  }();
  return cached;
}

bool isReparsePointPath(const std::wstring& path) {
  DWORD attr = GetFileAttributesW(path.c_str());
  return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
}

std::wstring getDesktopName(HDESK d) {
  if (!d) return L"";
  wchar_t name[128] = {};
  DWORD needed = 0;
  if (!GetUserObjectInformationW(d, UOI_NAME, name, sizeof(name), &needed)) return L"";
  return std::wstring(name);
}

bool isDefaultInputDesktop() {
  HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (!d) return false;
  std::wstring name = getDesktopName(d);
  CloseDesktop(d);
  return _wcsicmp(name.c_str(), L"Default") == 0;
}

// Resolve a private receive directory owned by the active console user (when running as LocalSystem)
// instead of world-writable C:\Users\Public, rejecting any NTFS reparse points / junctions.
std::string windowsPrivateReceiveRoot(const wchar_t* leafName, const std::string& normalFallback) {
  if (!isRunningAsSystem()) return normalFallback;

  DWORD sid = WTSGetActiveConsoleSessionId();
  if (sid != 0xFFFFFFFFu) {
    HANDLE userTok = nullptr;
    if (WTSQueryUserToken(sid, &userTok)) {
      DWORD cap = MAX_PATH;
      std::wstring prof(cap, L'\0');
      BOOL gotProf = GetUserProfileDirectoryW(userTok, &prof[0], &cap);
      if (!gotProf && GetLastError() == ERROR_INSUFFICIENT_BUFFER && cap > 0 && cap <= 32768) {
        prof.resize(cap);
        gotProf = GetUserProfileDirectoryW(userTok, &prof[0], &cap);
      }
      if (gotProf) {
        size_t nul = prof.find(L'\0');
        if (nul != std::wstring::npos) prof.resize(nul);
        while (!prof.empty() && (prof.back() == L'\\' || prof.back() == L'/')) prof.pop_back();
        std::wstring pAppData = prof + L"\\AppData";
        std::wstring pLocal = pAppData + L"\\Local";
        std::wstring pTemp = pLocal + L"\\Temp";
        std::wstring pTarget = pTemp + L"\\" + leafName;
        if (!prof.empty() &&
            !isReparsePointPath(prof) && !isReparsePointPath(pAppData) &&
            !isReparsePointPath(pLocal) && !isReparsePointPath(pTemp) &&
            !isReparsePointPath(pTarget)) {
          // Briefly impersonate the logged-in console user so any newly created leaf directory
          // inherits that user's private ACL and ownership.
          if (ImpersonateLoggedOnUser(userTok)) {
            CreateDirectoryW(pTemp.c_str(), nullptr);
            CreateDirectoryW(pTarget.c_str(), nullptr);
            RevertToSelf();
          } else {
            CreateDirectoryW(pTemp.c_str(), nullptr);
            CreateDirectoryW(pTarget.c_str(), nullptr);
          }
          DWORD attr = GetFileAttributesW(pTarget.c_str());
          if (attr != INVALID_FILE_ATTRIBUTES &&
              (attr & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
              (attr & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
            CloseHandle(userTok);
            return wideToUtf8(pTarget.c_str(), pTarget.size());
          }
        }
      }
      CloseHandle(userTok);
    }
  }

  // Fallback when no interactive user is logged in: private ProgramData subdir (never C:\Users\Public).
  wchar_t pd[MAX_PATH] = {};
  DWORD n = GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH);
  std::wstring base = (n > 0 && n < MAX_PATH) ? std::wstring(pd, n) : L"C:\\ProgramData";
  std::wstring dir = base + L"\\OpenSynergy\\" + leafName;
  if (!isReparsePointPath(base + L"\\OpenSynergy") && !isReparsePointPath(dir)) {
    CreateDirectoryW((base + L"\\OpenSynergy").c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);
    return wideToUtf8(dir.c_str(), dir.size());
  }
  return "";
}

std::string windowsClipboardReceiveRoot() {
  return windowsPrivateReceiveRoot(L"OpenSynergy-Clipboard", defaultClipboardReceiveRoot());
}

std::string windowsDragReceiveRoot() {
  return windowsPrivateReceiveRoot(L"OpenSynergy-Drop", defaultDragDropReceiveRoot());
}

struct WinClipboard : IClipboard {
  HWND hwnd = nullptr;
  HDESK origDesk = nullptr;
  HDESK ownedDesk = nullptr;
  Gdiplus gdip;
  UINT cfPng = RegisterClipboardFormatW(L"PNG");
  UINT cfDropEffect = RegisterClipboardFormatW(L"Preferred DropEffect");

  // If worker booted on Winlogon before user login, actively re-attach
  // the clipboard thread to Default desktop once user logs in.
  bool ensureOnDefaultDesktop() {
    if (!isDefaultInputDesktop()) return false;
    HDESK curDesk = GetThreadDesktop(GetCurrentThreadId());
    if (!origDesk) origDesk = curDesk;
    std::wstring cur = getDesktopName(curDesk);
    if (_wcsicmp(cur.c_str(), L"Default") == 0) return true;

    HDESK defDesk = OpenDesktopW(L"Default", 0, FALSE,
                                 DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS |
                                     DESKTOP_CREATEWINDOW | DESKTOP_ENUMERATE);
    if (!defDesk) defDesk = OpenDesktopW(L"Default", 0, FALSE, MAXIMUM_ALLOWED);
    if (!defDesk) return false;

    if (hwnd) {
      DestroyWindow(hwnd);
      hwnd = nullptr;
    }
    if (!SetThreadDesktop(defDesk)) {
      CloseDesktop(defDesk);
      return false;
    }
    if (ownedDesk) CloseDesktop(ownedDesk);
    ownedDesk = defDesk;
    OSYN_LOGI("clipboard thread attached to Default desktop");
    return true;
  }

  void ensureWindow() {
    if (hwnd) return;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.lpszClassName = L"OpenSynergyClipboardOwner";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
  }

  bool openClipboard() {
    if (!ensureOnDefaultDesktop()) return false;
    ensureWindow();
    if (!hwnd) return false;
    for (int i = 0; i < 20; ++i) {
      if (OpenClipboard(hwnd)) return true;
      Sleep(15);
    }
    return false;
  }

  std::string receiveRoot() const override { return windowsClipboardReceiveRoot(); }
  std::string dragReceiveRoot() const override { return windowsDragReceiveRoot(); }

  uint64_t changeCount() override {
    if (!ensureOnDefaultDesktop()) return 0;
    return uint64_t(GetClipboardSequenceNumber());
  }

  void pump(int timeoutMs) override {
    if (hwnd) {
      MsgWaitForMultipleObjects(0, nullptr, FALSE, DWORD(timeoutMs), QS_ALLINPUT);
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    } else {
      Sleep(DWORD(timeoutMs));
    }
  }

  void threadShutdown() override {
    if (hwnd) DestroyWindow(hwnd);
    hwnd = nullptr;
    if (ownedDesk) {
      if (origDesk) SetThreadDesktop(origDesk);
      CloseDesktop(ownedDesk);
      ownedDesk = nullptr;
    }
    gdip.term();
  }

  std::vector<uint8_t> dibToPng(const std::vector<uint8_t>& dib, size_t maxBytes) {
    std::vector<uint8_t> bmp;
    if (!dibToBmpFile(dib, bmp)) return {};
    if (!gdip.init()) return bmp;
    std::vector<uint8_t> png;
    IStream* in = streamFromBytes(bmp);
    if (!in) return bmp;
    void* bitmap = nullptr;
    if (gdip.fromStream(in, &bitmap) == 0 && bitmap) {
      IStream* out = nullptr;
      if (CreateStreamOnHGlobal(nullptr, TRUE, &out) == S_OK) {
        if (gdip.save(bitmap, out, &kPngEncoder, nullptr) == 0) bytesFromStream(out, maxBytes, png);
        out->Release();
      }
      gdip.dispose(bitmap);
    }
    in->Release();
    return png.empty() ? bmp : png;
  }

  std::vector<uint8_t> imageToDib(const std::vector<uint8_t>& img) {
    if (looksLikeBmp(img)) return std::vector<uint8_t>(img.begin() + 14, img.end());
    if (!gdip.init()) return {};
    std::vector<uint8_t> dib;
    IStream* in = streamFromBytes(img);
    if (!in) return {};
    void* bitmap = nullptr;
    HBITMAP hbm = nullptr;
    if (gdip.fromStream(in, &bitmap) == 0 && bitmap) {
      gdip.toHbitmap(bitmap, &hbm, 0xFFFFFFFF);
      gdip.dispose(bitmap);
    }
    in->Release();
    if (!hbm) return {};
    BITMAP bm{};
    if (GetObjectW(hbm, sizeof(bm), &bm) &&
        bm.bmWidth > 0 && bm.bmHeight > 0 &&
        bm.bmWidth <= kMaxDibDimension && bm.bmHeight <= kMaxDibDimension) {
      uint64_t stride64 = (uint64_t(bm.bmWidth) * 3ULL + 3ULL) & ~3ULL;
      uint64_t imgBytes64 = stride64 * uint64_t(bm.bmHeight);
      uint64_t total64 = uint64_t(sizeof(BITMAPINFOHEADER)) + imgBytes64;
      if (imgBytes64 > 0 && imgBytes64 <= kMaxDibImageBytes && total64 <= SIZE_MAX) {
        BITMAPINFOHEADER bih{};
        bih.biSize = sizeof(bih);
        bih.biWidth = bm.bmWidth;
        bih.biHeight = bm.bmHeight;
        bih.biPlanes = 1;
        bih.biBitCount = 24;
        bih.biCompression = BI_RGB;
        bih.biSizeImage = DWORD(imgBytes64);
        HDC dc = GetDC(nullptr);
        if (dc) {
          try {
            dib.resize(size_t(total64));
            std::memcpy(dib.data(), &bih, sizeof(bih));
            int lines = GetDIBits(dc, hbm, 0, UINT(bm.bmHeight), dib.data() + sizeof(bih),
                                  reinterpret_cast<BITMAPINFO*>(dib.data()), DIB_RGB_COLORS);
            if (lines <= 0) dib.clear();
          } catch (const std::bad_alloc&) {
            dib.clear();
          }
          ReleaseDC(nullptr, dc);
        }
      }
    }
    DeleteObject(hbm);
    return dib;
  }

  bool readFiltered(ClipboardContent& out, size_t maxBytes,
                    bool allowText, bool allowImage, bool allowFiles,
                    std::string& note) override {
    if (!ensureOnDefaultDesktop()) return false;
    std::vector<std::string> paths;
    std::vector<uint8_t> png, dib;
    bool textTooLarge = false;
    bool imgTooLarge = false;
    if (!openClipboard()) {
      note = "clipboard is busy (held by another application)";
      return false;
    }
    try {
      ClipboardGuard cg(true);
      if (allowFiles && IsClipboardFormatAvailable(CF_HDROP)) {
        HDROP drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
        if (drop) {
          UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
          for (UINT i = 0; i < count; ++i) {
            UINT len = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring w(size_t(len) + 1, L'\0');
            UINT got = DragQueryFileW(drop, i, &w[0], len + 1);
            if (got) paths.push_back(wideToUtf8(w.c_str(), got));
          }
        }
      }
      if (paths.empty()) {
        if (allowText && IsClipboardFormatAvailable(CF_UNICODETEXT)) {
          HANDLE h = GetClipboardData(CF_UNICODETEXT);
          if (h) {
            SIZE_T rawBytes = GlobalSize(h);
            if (rawBytes > maxBytes * 4 + 16) {
              textTooLarge = true;
            } else {
              GlobalLockGuard lk(h);
              if (lk.ptr) {
                const wchar_t* w = static_cast<const wchar_t*>(lk.ptr);
                size_t cap = rawBytes / sizeof(wchar_t);
                size_t n = 0;
                while (n < cap && w[n]) ++n;
                out.text = normalizeNewlinesLF(wideToUtf8(w, n));
              }
            }
          }
        }
        // Preserve image alongside text when both exist.
        if (allowImage) {
          // Allow uncompressed CF_DIB up to 4x maxBytes (capped at 256MB) before PNG compression.
          size_t dibCap = std::min<size_t>(size_t(kMaxDibImageBytes),
                                           maxBytes <= SIZE_MAX / 4 ? maxBytes * 4 : SIZE_MAX);
          if (cfPng && IsClipboardFormatAvailable(cfPng)) {
            bytesFromGlobal(GetClipboardData(cfPng), maxBytes, png, imgTooLarge);
          }
          if (png.empty() && !imgTooLarge && IsClipboardFormatAvailable(CF_DIB)) {
            bytesFromGlobal(GetClipboardData(CF_DIB), dibCap, dib, imgTooLarge);
          }
        }
      }
    } catch (const std::bad_alloc&) {
      note = "clipboard memory allocation failed";
      return false;
    }

    // Zero-RAM streaming: hand paths directly to ClipStreamEncoder without loading files into RAM.
    if (!paths.empty()) {
      out.filePaths = std::move(paths);
      return true;
    }
    if (textTooLarge || out.text.size() > maxBytes) {
      note = "copied text exceeds the clipboard size limit, not synced";
      out.text.clear();
    }
    if (allowImage) {
      std::vector<uint8_t> encoded;
      if (looksLikePng(png)) encoded = std::move(png);
      else if (!dib.empty()) encoded = dibToPng(dib, maxBytes);
      if (imgTooLarge || encoded.size() > maxBytes) {
        if (out.text.empty()) note = "copied image exceeds the clipboard size limit, not synced";
      } else if (!encoded.empty() && out.text.size() + encoded.size() <= maxBytes) {
        out.image = std::move(encoded);
      }
    }
    return !out.empty();
  }

  bool read(ClipboardContent& out, size_t maxBytes, std::string& note) override {
    return readFiltered(out, maxBytes, true, true, true, note);
  }

  bool write(const ClipboardContent& in, std::string& note) override {
    if (!ensureOnDefaultDesktop()) return false;
    std::vector<std::string> top = in.filePaths;
    if (top.empty() && !in.files.empty()) {
      std::string err;
      materializeClipboardFiles(in.files, receiveRoot(), top, err);
      if (!err.empty()) note = err;
    }
    std::vector<uint8_t> dropBytes;
    if (!top.empty()) {
      std::wstring list;
      for (auto& p : top) {
        std::wstring w = utf8ToWide(p);
        for (auto& ch : w) if (ch == L'/') ch = L'\\';
        list += w;
        list.push_back(L'\0');
      }
      list.push_back(L'\0');
      DropFilesHeader hdr{};
      hdr.pFiles = sizeof(DropFilesHeader);
      hdr.fWide = TRUE;
      dropBytes.resize(sizeof(hdr) + list.size() * sizeof(wchar_t));
      std::memcpy(dropBytes.data(), &hdr, sizeof(hdr));
      std::memcpy(dropBytes.data() + sizeof(hdr), list.data(), list.size() * sizeof(wchar_t));
    }
    std::wstring text;
    if (top.empty() && !in.text.empty()) text = utf8ToWide(toCRLF(in.text));
    std::vector<uint8_t> dib;
    const std::vector<uint8_t>* pngPtr = nullptr;
    if (top.empty() && !in.image.empty()) {
      dib = imageToDib(in.image);
      if (looksLikePng(in.image)) pngPtr = &in.image;
      if (dib.empty() && !pngPtr) note = "received image could not be decoded";
    }
    if (dropBytes.empty() && text.empty() && dib.empty() && !pngPtr) return false;

    if (!openClipboard()) {
      note = "clipboard is busy (held by another application)";
      return false;
    }
    ClipboardGuard cg(true);
    EmptyClipboard();
    bool ok = true;
    auto put = [&](UINT fmt, const void* data, size_t n) {
      HGLOBAL h = globalFromBytes(data, n);
      if (!h) { ok = false; return; }
      if (!SetClipboardData(fmt, h)) { GlobalFree(h); ok = false; }
    };
    if (!dropBytes.empty()) {
      put(CF_HDROP, dropBytes.data(), dropBytes.size());
      DWORD effect = DROPEFFECT_COPY;
      if (cfDropEffect) put(cfDropEffect, &effect, sizeof(effect));
    }
    if (!text.empty()) put(CF_UNICODETEXT, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
    if (!dib.empty()) put(CF_DIB, dib.data(), dib.size());
    if (pngPtr && cfPng) put(cfPng, pngPtr->data(), pngPtr->size());
    return ok;
  }
};

}  // namespace

std::unique_ptr<IClipboard> createRealClipboard() { return std::make_unique<WinClipboard>(); }

}  // namespace osyn
