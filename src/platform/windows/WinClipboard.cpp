// Windows clipboard backend (Windows 7 SP1 compatible): CF_UNICODETEXT,
// images (registered "PNG" format + CF_DIB) and zero-RAM streaming Explorer
// file copies (CF_HDROP). Automatically re-attaches to Default desktop when
// running as LocalSystem service after pre-logon boot.
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include "Clipboard.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <cstring>
#include <string>
#include <vector>

namespace osyn {
namespace {

std::wstring utf8ToWide(const std::string& s) {
  if (s.empty()) return L"";
  int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  if (need <= 0) return L"";
  std::wstring out(size_t(need), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &out[0], need);
  return out;
}

std::string wideToUtf8(const wchar_t* w, size_t n) {
  if (!w || n == 0) return "";
  int need = WideCharToMultiByte(CP_UTF8, 0, w, int(n), nullptr, 0, nullptr, nullptr);
  if (need <= 0) return "";
  std::string out(size_t(need), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, int(n), &out[0], need, nullptr, nullptr);
  return out;
}

HGLOBAL globalFromBytes(const void* data, size_t n) {
  HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n ? n : 1);
  if (!h) return nullptr;
  void* p = GlobalLock(h);
  if (!p) { GlobalFree(h); return nullptr; }
  if (n) std::memcpy(p, data, n);
  GlobalUnlock(h);
  return h;
}

bool bytesFromGlobal(HANDLE h, std::vector<uint8_t>& out) {
  if (!h) return false;
  SIZE_T n = GlobalSize(h);
  const void* p = GlobalLock(h);
  if (!p) return false;
  out.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
  GlobalUnlock(h);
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
    dll = LoadLibraryW(L"gdiplus.dll");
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
    if (dll) FreeLibrary(dll);
    dll = nullptr;
  }
};

IStream* streamFromBytes(const std::vector<uint8_t>& b) {
  HGLOBAL h = globalFromBytes(b.data(), b.size());
  if (!h) return nullptr;
  IStream* s = nullptr;
  if (CreateStreamOnHGlobal(h, TRUE, &s) != S_OK) { GlobalFree(h); return nullptr; }
  return s;
}

bool bytesFromStream(IStream* s, std::vector<uint8_t>& out) {
  HGLOBAL h = nullptr;
  if (GetHGlobalFromStream(s, &h) != S_OK) return false;
  STATSTG st{};
  if (s->Stat(&st, STATFLAG_NONAME) != S_OK) return false;
  size_t n = size_t(st.cbSize.QuadPart);
  const void* p = GlobalLock(h);
  if (!p) return false;
  out.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
  GlobalUnlock(h);
  return true;
}

bool dibToBmpFile(const std::vector<uint8_t>& dib, std::vector<uint8_t>& bmp) {
  if (dib.size() < sizeof(BITMAPINFOHEADER)) return false;
  BITMAPINFOHEADER bih;
  std::memcpy(&bih, dib.data(), sizeof(bih));
  if (bih.biSize < sizeof(BITMAPINFOHEADER) || bih.biSize > dib.size()) return false;
  size_t colors = bih.biClrUsed ? bih.biClrUsed : (bih.biBitCount <= 8 ? (size_t(1) << bih.biBitCount) : 0);
  size_t masks = 0;
  if (bih.biSize == sizeof(BITMAPINFOHEADER)) {
    if (bih.biCompression == BI_BITFIELDS) masks = 12;
    else if (bih.biCompression == 6) masks = 16;
  }
  size_t off = 14 + bih.biSize + masks + colors * 4;
  if (off > 14 + dib.size()) return false;
  bmp.clear();
  bmp.reserve(14 + dib.size());
  auto put16 = [&](uint16_t v) { bmp.push_back(uint8_t(v)); bmp.push_back(uint8_t(v >> 8)); };
  auto put32 = [&](uint32_t v) { put16(uint16_t(v)); put16(uint16_t(v >> 16)); };
  bmp.push_back('B'); bmp.push_back('M');
  put32(uint32_t(14 + dib.size()));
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
  static int cached = -1;
  if (cached >= 0) return cached != 0;
  cached = 0;
  HANDLE tok = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
    BYTE buf[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)] = {};
    DWORD len = 0;
    if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len)) {
      auto* tu = reinterpret_cast<TOKEN_USER*>(buf);
      if (IsWellKnownSid(tu->User.Sid, WinLocalSystemSid)) cached = 1;
    }
    CloseHandle(tok);
  }
  return cached != 0;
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

std::string windowsClipboardReceiveRoot() {
  if (isRunningAsSystem()) {
    wchar_t pub[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"PUBLIC", pub, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return wideToUtf8(pub, n) + "\\OpenSynergy-Clipboard";
    return "C:\\Users\\Public\\OpenSynergy-Clipboard";
  }
  return defaultClipboardReceiveRoot();
}

struct WinClipboard : IClipboard {
  HWND hwnd = nullptr;
  HDESK ownedDesk = nullptr;
  Gdiplus gdip;
  UINT cfPng = RegisterClipboardFormatW(L"PNG");
  UINT cfDropEffect = RegisterClipboardFormatW(L"Preferred DropEffect");

  // P0 fix: if worker booted on Winlogon before user login, actively re-attach
  // the clipboard thread to Default desktop once user logs in!
  bool ensureOnDefaultDesktop() {
    if (!isDefaultInputDesktop()) return false;
    std::wstring cur = getDesktopName(GetThreadDesktop(GetCurrentThreadId()));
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
    for (int i = 0; i < 20; ++i) {
      if (OpenClipboard(hwnd)) return true;
      Sleep(15);
    }
    return false;
  }

  std::string receiveRoot() const override { return windowsClipboardReceiveRoot(); }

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
    if (ownedDesk) CloseDesktop(ownedDesk);
    ownedDesk = nullptr;
    gdip.term();
  }

  std::vector<uint8_t> dibToPng(const std::vector<uint8_t>& dib) {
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
        if (gdip.save(bitmap, out, &kPngEncoder, nullptr) == 0) bytesFromStream(out, png);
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
    if (GetObjectW(hbm, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
      BITMAPINFOHEADER bih{};
      bih.biSize = sizeof(bih);
      bih.biWidth = bm.bmWidth;
      bih.biHeight = bm.bmHeight;
      bih.biPlanes = 1;
      bih.biBitCount = 24;
      bih.biCompression = BI_RGB;
      size_t stride = (size_t(bm.bmWidth) * 3 + 3) & ~size_t(3);
      bih.biSizeImage = DWORD(stride * size_t(bm.bmHeight));
      dib.resize(sizeof(bih) + bih.biSizeImage);
      std::memcpy(dib.data(), &bih, sizeof(bih));
      HDC dc = GetDC(nullptr);
      int lines = GetDIBits(dc, hbm, 0, UINT(bm.bmHeight), dib.data() + sizeof(bih),
                            reinterpret_cast<BITMAPINFO*>(dib.data()), DIB_RGB_COLORS);
      ReleaseDC(nullptr, dc);
      if (lines <= 0) dib.clear();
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
    if (!openClipboard()) {
      note = "clipboard is busy (held by another application)";
      return false;
    }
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
        const wchar_t* w = h ? static_cast<const wchar_t*>(GlobalLock(h)) : nullptr;
        if (w) {
          size_t cap = GlobalSize(h) / sizeof(wchar_t);
          size_t n = 0;
          while (n < cap && w[n]) ++n;
          out.text = normalizeNewlinesLF(wideToUtf8(w, n));
          GlobalUnlock(h);
        }
      }
      // P2: preserve image alongside text when both exist.
      if (allowImage) {
        if (cfPng && IsClipboardFormatAvailable(cfPng)) bytesFromGlobal(GetClipboardData(cfPng), png);
        if (png.empty() && IsClipboardFormatAvailable(CF_DIB)) bytesFromGlobal(GetClipboardData(CF_DIB), dib);
      }
    }
    CloseClipboard();

    // Zero-RAM streaming: hand paths directly to ClipStreamEncoder without loading files into RAM!
    if (!paths.empty()) {
      out.filePaths = std::move(paths);
      return true;
    }
    if (out.text.size() > maxBytes) {
      note = "copied text exceeds the clipboard size limit, not synced";
      out.text.clear();
    }
    if (allowImage) {
      std::vector<uint8_t> encoded;
      if (looksLikePng(png)) encoded = std::move(png);
      else if (!dib.empty()) encoded = dibToPng(dib);
      if (encoded.size() > maxBytes) {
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
      materializeClipboardFiles(in.files, windowsClipboardReceiveRoot(), top, err);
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
    CloseClipboard();
    return ok;
  }
};

}  // namespace

std::unique_ptr<IClipboard> createRealClipboard() { return std::make_unique<WinClipboard>(); }

}  // namespace osyn
