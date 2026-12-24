// Linux clipboard backend: event-driven XFixesSelectionNotify change tracking
// (zero-polling, arbitrary size) + safe fork/execvp("xclip") with restored
// SIGPIPE=SIG_DFL, bounded poll() timeouts, and full TARGETS support
// (UTF8_STRING, image/png, image/bmp, text/uri-list).
#include "Clipboard.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef OSYN_HAVE_X11
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace osyn {
namespace {

#ifdef OSYN_HAVE_X11

bool looksLikePng(const std::vector<uint8_t>& b) {
  return b.size() > 8 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G';
}

bool looksLikeBmp(const std::vector<uint8_t>& b) {
  return b.size() > 54 && b[0] == 'B' && b[1] == 'M';
}

int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::string percentEncodeUriPath(const std::string& path) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(path.size() + 16);
  for (unsigned char c : path) {
    bool safe = (std::isalnum(c) != 0) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~';
    if (safe) {
      out.push_back(char(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0xF]);
      out.push_back(kHex[c & 0xF]);
    }
  }
  return out;
}

bool parseFileUriLine(const std::string& rawLine, std::string& outPath) {
  std::string line = rawLine;
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
  if (line.empty() || line[0] == '#') return false;
  if (line.rfind("file://", 0) != 0) return false;
  std::string rest = line.substr(7);
  // Accept file:///path or file://localhost/path; reject remote hosts.
  if (rest.rfind("localhost/", 0) == 0) rest = rest.substr(9);
  if (rest.empty() || rest[0] != '/') return false;

  std::string decoded;
  decoded.reserve(rest.size());
  for (size_t i = 0; i < rest.size(); ++i) {
    if (rest[i] == '%' && i + 2 < rest.size()) {
      int hi = hexVal(rest[i + 1]);
      int lo = hexVal(rest[i + 2]);
      if (hi >= 0 && lo >= 0) {
        char ch = char((hi << 4) | lo);
        if (ch == '\0') return false;
        decoded.push_back(ch);
        i += 2;
        continue;
      }
    }
    decoded.push_back(rest[i]);
  }
  outPath = std::move(decoded);
  return !outPath.empty();
}

void setNonBlockCloexec(int fd) {
  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  int fdfl = ::fcntl(fd, F_GETFD, 0);
  if (fdfl >= 0) ::fcntl(fd, F_SETFD, fdfl | FD_CLOEXEC);
}

int waitChildWithTimeout(pid_t pid, int timeoutMs) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  int status = 0;
  while (true) {
    pid_t r = ::waitpid(pid, &status, WNOHANG);
    if (r == pid) return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
    if (r < 0 && errno != EINTR) return -1;
    if (std::chrono::steady_clock::now() >= deadline) {
      ::kill(pid, SIGKILL);
      while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
      return -1;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

// Execute `xclip` directly via fork + execvp (no /bin/sh), restoring SIGPIPE=SIG_DFL
// in the child so netInit()'s SIG_IGN never hangs xclip, and enforcing bounded timeouts.
bool runXclipRead(const std::vector<const char*>& args, std::vector<uint8_t>& out,
                  size_t maxBytes, bool& tooLarge, int timeoutMs = 3000) {
  out.clear();
  tooLarge = false;
  int pipefd[2]{-1, -1};
  if (::pipe(pipefd) != 0) return false;
  setNonBlockCloexec(pipefd[0]);

  pid_t pid = ::fork();
  if (pid < 0) {
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    return false;
  }
  if (pid == 0) {
    ::signal(SIGPIPE, SIG_DFL);
    int devnull = ::open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      ::dup2(devnull, STDIN_FILENO);
      ::dup2(devnull, STDERR_FILENO);
      if (devnull > STDERR_FILENO) ::close(devnull);
    }
    ::dup2(pipefd[1], STDOUT_FILENO);
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>("xclip"));
    for (const char* a : args) argv.push_back(const_cast<char*>(a));
    argv.push_back(nullptr);
    ::execvp("xclip", argv.data());
    ::_exit(127);
  }
  ::close(pipefd[1]);

  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  uint8_t buf[8192];
  bool aborted = false;
  while (true) {
    auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                   deadline - std::chrono::steady_clock::now())
                   .count();
    if (rem <= 0) {
      aborted = true;
      break;
    }
    struct pollfd pfd{};
    pfd.fd = pipefd[0];
    pfd.events = POLLIN;
    int pr = ::poll(&pfd, 1, int(rem));
    if (pr < 0) {
      if (errno == EINTR) continue;
      aborted = true;
      break;
    }
    if (pr == 0) {
      aborted = true;
      break;
    }
    ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
    if (n > 0) {
      if (out.size() + size_t(n) > maxBytes) {
        tooLarge = true;
        aborted = true;
        break;
      }
      out.insert(out.end(), buf, buf + n);
    } else if (n == 0) {
      break;
    } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
      aborted = true;
      break;
    }
  }
  ::close(pipefd[0]);

  if (aborted) {
    ::kill(pid, SIGKILL);
    int st = 0;
    while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    out.clear();
    return false;
  }
  int rc = waitChildWithTimeout(pid, 1000);
  if (rc != 0) {
    out.clear();
    return false;
  }
  return !out.empty();
}

bool runXclipWrite(const std::vector<const char*>& args, const uint8_t* data, size_t len,
                   int timeoutMs = 3000) {
  int pipefd[2]{-1, -1};
  if (::pipe(pipefd) != 0) return false;
  setNonBlockCloexec(pipefd[1]);

  pid_t pid = ::fork();
  if (pid < 0) {
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    return false;
  }
  if (pid == 0) {
    ::signal(SIGPIPE, SIG_DFL);
    int devnull = ::open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      ::dup2(devnull, STDOUT_FILENO);
      ::dup2(devnull, STDERR_FILENO);
      if (devnull > STDERR_FILENO) ::close(devnull);
    }
    ::dup2(pipefd[0], STDIN_FILENO);
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>("xclip"));
    for (const char* a : args) argv.push_back(const_cast<char*>(a));
    argv.push_back(nullptr);
    ::execvp("xclip", argv.data());
    ::_exit(127);
  }
  ::close(pipefd[0]);

  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  size_t off = 0;
  bool writeErr = false;
  while (off < len) {
    auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                   deadline - std::chrono::steady_clock::now())
                   .count();
    if (rem <= 0) {
      writeErr = true;
      break;
    }
    struct pollfd pfd{};
    pfd.fd = pipefd[1];
    pfd.events = POLLOUT;
    int pr = ::poll(&pfd, 1, int(rem));
    if (pr < 0) {
      if (errno == EINTR) continue;
      writeErr = true;
      break;
    }
    if (pr == 0) {
      writeErr = true;
      break;
    }
    ssize_t n = ::write(pipefd[1], data + off, len - off);
    if (n > 0) {
      off += size_t(n);
    } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
      continue;
    } else {
      writeErr = true;
      break;
    }
  }
  ::close(pipefd[1]);

  if (writeErr) {
    ::kill(pid, SIGKILL);
    int st = 0;
    while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return false;
  }
  return waitChildWithTimeout(pid, 2000) == 0;
}

struct LinuxClipboard : IClipboard {
  Display* dpy = nullptr;
  int xfixesEvBase = 0;
  bool hasXFixes = false;
  Atom clipAtom = None;
  uint64_t seq = 1;
  uint64_t fallbackHash = 0;
  int64_t lastFallbackPollMs = 0;

  LinuxClipboard() {
    XInitThreads();
    dpy = XOpenDisplay(nullptr);
    if (dpy) {
      int errBase = 0;
      clipAtom = XInternAtom(dpy, "CLIPBOARD", False);
      if (clipAtom != None && XFixesQueryExtension(dpy, &xfixesEvBase, &errBase)) {
        XFixesSelectSelectionInput(dpy, DefaultRootWindow(dpy), clipAtom,
                                   XFixesSetSelectionOwnerNotifyMask);
        XFlush(dpy);
        hasXFixes = true;
      }
    }
  }

  ~LinuxClipboard() override { threadShutdown(); }

  void threadShutdown() override {
    if (dpy) {
      XCloseDisplay(dpy);
      dpy = nullptr;
      hasXFixes = false;
    }
  }

  void drainXFixesEvents() {
    if (!dpy || !hasXFixes) return;
    while (XPending(dpy) > 0) {
      XEvent ev;
      XNextEvent(dpy, &ev);
      if (ev.type == xfixesEvBase + XFixesSelectionNotify) {
        auto* sev = reinterpret_cast<XFixesSelectionNotifyEvent*>(&ev);
        if (sev->selection == clipAtom) ++seq;
      }
    }
  }

  void pump(int timeoutMs) override {
    if (dpy && hasXFixes) {
      drainXFixesEvents();
      struct pollfd pfd{};
      pfd.fd = ConnectionNumber(dpy);
      pfd.events = POLLIN;
      if (::poll(&pfd, 1, std::max(0, timeoutMs)) > 0) {
        drainXFixesEvents();
      }
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(std::max(1, timeoutMs)));
  }

  uint64_t changeCount() override {
    if (dpy && hasXFixes) {
      drainXFixesEvents();
      return seq;
    }
    // Fallback when XFixes is unavailable: throttle probe to once per 500ms (never 25 forks/sec).
    int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count();
    if (now - lastFallbackPollMs >= 500) {
      lastFallbackPollMs = now;
      std::vector<uint8_t> tmp;
      bool tooLarge = false;
      if (runXclipRead({"-selection", "clipboard", "-o"}, tmp, 256 * 1024, tooLarge, 1000)) {
        uint64_t h = hashBytes(tmp);
        if (h != fallbackHash) { fallbackHash = h; ++seq; }
      }
    }
    return seq;
  }

  std::vector<std::string> queryTargets() {
    std::vector<uint8_t> raw;
    bool tooLarge = false;
    if (!runXclipRead({"-selection", "clipboard", "-o", "-t", "TARGETS"}, raw, 64 * 1024, tooLarge, 1000)) {
      return {};
    }
    std::vector<std::string> out;
    std::string s(reinterpret_cast<const char*>(raw.data()), raw.size());
    size_t pos = 0;
    while (pos < s.size()) {
      size_t nl = s.find('\n', pos);
      std::string line = (nl == std::string::npos) ? s.substr(pos) : s.substr(pos, nl - pos);
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
      if (!line.empty()) out.push_back(std::move(line));
      if (nl == std::string::npos) break;
      pos = nl + 1;
    }
    return out;
  }

  bool readFiltered(ClipboardContent& out, size_t maxBytes,
                    bool allowText, bool allowImage, bool allowFiles,
                    std::string& note) override {
    auto targets = queryTargets();
    auto hasTarget = [&](const char* t) {
      return std::find(targets.begin(), targets.end(), t) != targets.end();
    };

    // 1. Files via text/uri-list (zero-RAM streaming).
    if (allowFiles && hasTarget("text/uri-list")) {
      std::vector<uint8_t> raw;
      bool tooLarge = false;
      if (runXclipRead({"-selection", "clipboard", "-o", "-t", "text/uri-list"}, raw, 1024 * 1024, tooLarge)) {
        std::string s(reinterpret_cast<const char*>(raw.data()), raw.size());
        size_t pos = 0;
        while (pos < s.size()) {
          size_t nl = s.find('\n', pos);
          std::string line = (nl == std::string::npos) ? s.substr(pos) : s.substr(pos, nl - pos);
          std::string path;
          if (parseFileUriLine(line, path)) out.filePaths.push_back(std::move(path));
          if (nl == std::string::npos) break;
          pos = nl + 1;
        }
        if (!out.filePaths.empty()) return true;
      }
    }

    // 2. Plain text (prefer UTF8_STRING).
    if (allowText && (targets.empty() || hasTarget("UTF8_STRING") ||
                      hasTarget("text/plain;charset=utf-8") || hasTarget("text/plain") || hasTarget("STRING"))) {
      std::vector<uint8_t> raw;
      bool tooLarge = false;
      bool ok = false;
      if (hasTarget("UTF8_STRING")) {
        ok = runXclipRead({"-selection", "clipboard", "-o", "-t", "UTF8_STRING"}, raw, maxBytes, tooLarge);
      }
      if (!ok && !tooLarge) {
        ok = runXclipRead({"-selection", "clipboard", "-o"}, raw, maxBytes, tooLarge);
      }
      if (tooLarge) {
        note = "copied text exceeds the clipboard size limit, not synced";
      } else if (ok) {
        out.text = normalizeNewlinesLF(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()));
      }
    }

    // 3. Image (image/png or image/bmp).
    if (allowImage && (hasTarget("image/png") || hasTarget("image/bmp"))) {
      std::vector<uint8_t> raw;
      bool tooLarge = false;
      size_t remCap = (out.text.size() < maxBytes) ? (maxBytes - out.text.size()) : 0;
      bool ok = false;
      if (remCap > 0) {
        if (hasTarget("image/png")) {
          ok = runXclipRead({"-selection", "clipboard", "-o", "-t", "image/png"}, raw, remCap, tooLarge);
        } else if (hasTarget("image/bmp")) {
          ok = runXclipRead({"-selection", "clipboard", "-o", "-t", "image/bmp"}, raw, remCap, tooLarge);
        }
      }
      if (tooLarge) {
        if (out.text.empty()) note = "copied image exceeds the clipboard size limit, not synced";
      } else if (ok) {
        out.image = std::move(raw);
      }
    }
    return !out.empty();
  }

  bool read(ClipboardContent& out, size_t maxBytes, std::string& note) override {
    return readFiltered(out, maxBytes, true, true, true, note);
  }

  bool write(const ClipboardContent& in, std::string& note) override {
    bool ok = false;
    if (!in.filePaths.empty()) {
      std::string uris;
      for (const auto& p : in.filePaths) {
        uris += "file://" + percentEncodeUriPath(p) + "\r\n";
      }
      ok = runXclipWrite({"-selection", "clipboard", "-t", "text/uri-list", "-i"},
                         reinterpret_cast<const uint8_t*>(uris.data()), uris.size());
    } else if (!in.files.empty()) {
      std::vector<std::string> top;
      std::string err;
      if (materializeClipboardFiles(in.files, receiveRoot(), top, err)) {
        std::string uris;
        for (const auto& p : top) {
          uris += "file://" + percentEncodeUriPath(p) + "\r\n";
        }
        ok = runXclipWrite({"-selection", "clipboard", "-t", "text/uri-list", "-i"},
                           reinterpret_cast<const uint8_t*>(uris.data()), uris.size());
      } else {
        note = err;
      }
    } else if (!in.text.empty()) {
      std::string lf = normalizeNewlinesLF(in.text);
      ok = runXclipWrite({"-selection", "clipboard", "-t", "UTF8_STRING", "-i"},
                         reinterpret_cast<const uint8_t*>(lf.data()), lf.size());
      if (ok) {
        std::vector<uint8_t> b(lf.begin(), lf.end());
        fallbackHash = hashBytes(b);
      }
    } else if (!in.image.empty()) {
      const char* mime = looksLikeBmp(in.image) ? "image/bmp"
                                                : (looksLikePng(in.image) ? "image/png" : "image/png");
      ok = runXclipWrite({"-selection", "clipboard", "-t", mime, "-i"},
                         in.image.data(), in.image.size());
    }
    // Absorb our own XFixes selection-owner notification so EngineClipboard ignores it.
    if (ok && dpy && hasXFixes) {
      struct pollfd pfd{};
      pfd.fd = ConnectionNumber(dpy);
      pfd.events = POLLIN;
      if (::poll(&pfd, 1, 30) > 0) drainXFixesEvents();
    }
    return ok;
  }
};
#endif

}  // namespace

std::unique_ptr<IClipboard> createRealClipboard() {
#ifdef OSYN_HAVE_X11
  return std::make_unique<LinuxClipboard>();
#else
  return std::make_unique<NullClipboard>();
#endif
}

}  // namespace osyn
