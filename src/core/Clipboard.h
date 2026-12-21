#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace osyn {

// One file or directory taken from a "copy files" clipboard.
struct ClipFileEntry {
  std::string relPath;  // UTF-8, '/'-separated, relative; first component = copied item name
  bool isDir = false;
  std::vector<uint8_t> data;  // file contents (empty for directories)
};

// Platform-neutral clipboard snapshot exchanged between machines.
struct ClipboardContent {
  std::string text;              // UTF-8, '\n' line endings on the wire
  std::vector<uint8_t> image;    // encoded image: PNG preferred, BMP accepted
  std::vector<ClipFileEntry> files;

  bool empty() const { return text.empty() && image.empty() && files.empty(); }
  size_t byteSize() const;
  std::string summary() const;  // human readable, for logs
};

constexpr size_t kClipChunkBytes = 48 * 1024;  // per network frame (< kMaxPayload)

// Self-describing binary blob ("OSCB" v1) of a ClipboardContent.
std::vector<uint8_t> serializeClipboard(const ClipboardContent& c);
bool deserializeClipboard(const std::vector<uint8_t>& blob, ClipboardContent& out);
uint64_t hashBytes(const std::vector<uint8_t>& b);  // FNV-1a 64

std::string normalizeNewlinesLF(const std::string& s);  // CRLF / CR -> LF
std::string toCRLF(const std::string& s);               // LF -> CRLF

// Recursively read files / directories (UTF-8 paths) into entries. Symlinks are
// skipped. Returns false (with err) when the total size would exceed maxBytes.
bool collectClipboardFiles(const std::vector<std::string>& paths, size_t maxBytes,
                           std::vector<ClipFileEntry>& out, std::string& err);

// Make a network-supplied relative path safe for the local file system:
// strips absolute prefixes / empty / "." parts, rejects "..", replaces
// characters that are illegal on Windows. Returns "" if nothing usable is left.
std::string sanitizeClipRelPath(const std::string& rel);

// Write entries into a fresh sub-directory of receiveRoot (older transfers are
// pruned) and return the absolute UTF-8 paths of the top-level items.
bool materializeClipboardFiles(const std::vector<ClipFileEntry>& files, const std::string& receiveRoot,
                               std::vector<std::string>& topLevel, std::string& err);
// <system temp>/OpenSynergy-Clipboard
std::string defaultClipboardReceiveRoot();

std::string formatBytes(size_t n);

// Reassembles Clipboard chunk frames (see MsgType::Clipboard) into one blob.
class ClipAssembler {
 public:
  // Returns true when `out` holds a complete blob. `err` is set (once per
  // transfer) when a transfer is rejected, e.g. larger than maxBytes.
  bool feed(const std::vector<uint8_t>& payload, size_t maxBytes, std::vector<uint8_t>& out,
            std::string& err);
  void reset();

 private:
  bool active_ = false;
  uint32_t id_ = 0;
  uint32_t total_ = 0;
  uint32_t rejectedId_ = 0;
  bool hasRejected_ = false;
  std::vector<uint8_t> buf_;
};

}  // namespace osyn
