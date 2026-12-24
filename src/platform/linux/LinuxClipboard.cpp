// Linux clipboard backend: uses xclip when available in X11 sessions, with
// graceful in-memory fallback on headless environments.
#include "Clipboard.h"
#include "PlatformReal.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace osyn {
namespace {

#ifdef OSYN_HAVE_X11
bool runPipeRead(const char* cmd, std::vector<uint8_t>& out, size_t maxBytes) {
  out.clear();
  FILE* fp = popen(cmd, "r");
  if (!fp) return false;
  uint8_t buf[4096];
  size_t n = 0;
  while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0) {
    if (out.size() + n > maxBytes) { pclose(fp); out.clear(); return false; }
    out.insert(out.end(), buf, buf + n);
  }
  int rc = pclose(fp);
  return rc == 0 && !out.empty();
}

bool runPipeWrite(const char* cmd, const uint8_t* data, size_t len) {
  FILE* fp = popen(cmd, "w");
  if (!fp) return false;
  size_t written = len ? std::fwrite(data, 1, len, fp) : 0;
  int rc = pclose(fp);
  return rc == 0 && written == len;
}

struct LinuxClipboard : IClipboard {
  uint64_t seq = 0;
  uint64_t lastHash = 0;

  uint64_t changeCount() override {
    std::vector<uint8_t> tmp;
    if (runPipeRead("xclip -selection clipboard -o 2>/dev/null", tmp, 256 * 1024)) {
      uint64_t h = hashBytes(tmp);
      if (h != lastHash) { lastHash = h; ++seq; }
    }
    return seq;
  }

  bool read(ClipboardContent& out, size_t maxBytes, std::string&) override {
    std::vector<uint8_t> raw;
    if (runPipeRead("xclip -selection clipboard -o 2>/dev/null", raw, maxBytes)) {
      out.text = normalizeNewlinesLF(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()));
      return !out.text.empty();
    }
    return false;
  }

  bool write(const ClipboardContent& in, std::string& note) override {
    if (!in.filePaths.empty()) {
      std::string uris;
      for (const auto& p : in.filePaths) uris += "file://" + p + "\n";
      return runPipeWrite("xclip -selection clipboard -t text/uri-list -i 2>/dev/null",
                          reinterpret_cast<const uint8_t*>(uris.data()), uris.size());
    }
    if (!in.files.empty()) {
      std::vector<std::string> top;
      std::string err;
      if (materializeClipboardFiles(in.files, defaultClipboardReceiveRoot(), top, err)) {
        std::string uris;
        for (const auto& p : top) uris += "file://" + p + "\n";
        return runPipeWrite("xclip -selection clipboard -t text/uri-list -i 2>/dev/null",
                            reinterpret_cast<const uint8_t*>(uris.data()), uris.size());
      }
      note = err;
    }
    if (!in.text.empty()) {
      std::string lf = normalizeNewlinesLF(in.text);
      bool ok = runPipeWrite("xclip -selection clipboard -i 2>/dev/null",
                             reinterpret_cast<const uint8_t*>(lf.data()), lf.size());
      if (ok) {
        std::vector<uint8_t> b(lf.begin(), lf.end());
        lastHash = hashBytes(b);
      }
      return ok;
    }
    if (!in.image.empty()) {
      return runPipeWrite("xclip -selection clipboard -t image/png -i 2>/dev/null",
                          in.image.data(), in.image.size());
    }
    return false;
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
