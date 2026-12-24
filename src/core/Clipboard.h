#pragma once
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace osyn {

// RAII lease pinning a clipboard receive directory against concurrent pruning while in use.
struct ClipReceiveDirLease {
  std::string dirPath;
  explicit ClipReceiveDirLease(std::string p);
  ~ClipReceiveDirLease();
  ClipReceiveDirLease(const ClipReceiveDirLease&) = delete;
  ClipReceiveDirLease& operator=(const ClipReceiveDirLease&) = delete;
};

// One file or directory taken from a "copy files" clipboard.
struct ClipFileEntry {
  std::string relPath;  // UTF-8, '/'-separated, relative; first component = copied item name
  bool isDir = false;
  std::vector<uint8_t> data;  // file contents (empty for directories)
};

// Lightweight on-disk reference used for zero-RAM streaming transfers.
struct ClipFileRef {
  std::string relPath;
  std::string absPath;  // empty if backed by in-memory ClipFileEntry
  bool isDir = false;
  uint64_t size = 0;
};

// Platform-neutral clipboard snapshot exchanged between machines.
struct ClipboardContent {
  std::string text;              // UTF-8, '\n' line endings on the wire
  std::vector<uint8_t> image;    // encoded image: PNG preferred, BMP accepted
  std::vector<ClipFileEntry> files;
  std::vector<std::string> filePaths;  // optional on-disk top-level paths for streaming read/write
  std::shared_ptr<ClipReceiveDirLease> dirLease;  // keeps streamed receive directory pinned while referenced

  bool empty() const { return text.empty() && image.empty() && files.empty() && filePaths.empty(); }
  size_t byteSize() const;
  std::string summary() const;  // human readable, for logs
};

struct ClipTransferProgress {
  bool active = false;
  bool sending = false;
  std::string peer;
  std::string summary;
  uint64_t bytesDone = 0;
  uint64_t bytesTotal = 0;
};

constexpr size_t kClipChunkBytes = 48 * 1024;  // per network frame (< kMaxPayload)

constexpr uint8_t kClipFlagText = 1 << 0;
constexpr uint8_t kClipFlagImage = 1 << 1;
constexpr uint8_t kClipFlagFiles = 1 << 2;

// Self-describing binary blob ("OSCB" v1) of a ClipboardContent.
std::vector<uint8_t> serializeClipboard(const ClipboardContent& c);
bool deserializeClipboard(const std::vector<uint8_t>& blob, ClipboardContent& out);
uint64_t hashBytes(const std::vector<uint8_t>& b);  // FNV-1a 64

std::string normalizeNewlinesLF(const std::string& s);  // CRLF / CR -> LF
std::string toCRLF(const std::string& s);               // LF -> CRLF

// Recursively scan files/directories into metadata refs WITHOUT loading contents into RAM.
bool scanClipboardFiles(const std::vector<std::string>& paths, size_t maxBytes,
                        std::vector<ClipFileRef>& out, uint64_t& totalPayloadBytes, std::string& err);

// Recursively read files / directories (UTF-8 paths) into in-memory entries (legacy/tests).
bool collectClipboardFiles(const std::vector<std::string>& paths, size_t maxBytes,
                           std::vector<ClipFileEntry>& out, std::string& err);

// Make a network-supplied relative path safe for the local file system.
std::string sanitizeClipRelPath(const std::string& rel);

// Write entries into a fresh sub-directory of receiveRoot (older unpinned transfers are pruned).
bool materializeClipboardFiles(const std::vector<ClipFileEntry>& files, const std::string& receiveRoot,
                               std::vector<std::string>& topLevel, std::string& err,
                               std::shared_ptr<ClipReceiveDirLease>* outLease = nullptr);

// Prepare a fresh receive directory under receiveRoot (pruning old unpinned ones).
bool prepareClipboardReceiveDir(const std::string& receiveRoot, std::string& outDirUtf8, std::string& err,
                                std::shared_ptr<ClipReceiveDirLease>* outLease = nullptr);

// User-private clipboard / drag-drop receive roots (0700 on POSIX).
std::string defaultClipboardReceiveRoot();
std::string defaultDragDropReceiveRoot();

std::string formatBytes(uint64_t n);

// Streaming encoder for "OSCB" v1 format: reads disk files chunk-by-chunk (~48KB RAM).
class ClipStreamEncoder {
 public:
  bool initFromContent(const ClipboardContent& content, size_t maxBytes, std::string& err);
  bool initFromFiles(const std::vector<std::string>& paths, size_t maxBytes, std::string& err);

  uint64_t totalWireBytes() const { return totalWireBytes_; }
  uint8_t flags() const { return flags_; }
  std::string summary() const { return summary_; }
  uint32_t fileCount() const { return fileCount_; }

  // Produce up to maxChunk bytes of the OSCB v1 wire stream. Returns false on EOF or error.
  bool nextChunk(std::vector<uint8_t>& out, size_t maxChunk = kClipChunkBytes);
  bool finished() const { return finished_; }
  bool failed() const { return failed_; }
  std::string lastError() const { return lastError_; }
  uint64_t runningHash() const { return hash_; }

 private:
  struct Item {
    uint8_t kind = 0;
    std::string name;
    std::string absPath;
    std::vector<uint8_t> memData;
    uint64_t dataLen = 0;
  };
  void finalizePlan();
  void appendPending(const uint8_t* p, size_t n);

  std::vector<Item> items_;
  size_t itemIdx_ = 0;
  bool itemHeaderSent_ = false;
  uint64_t itemBytesSent_ = 0;
  std::ifstream curFile_;
  std::vector<uint8_t> pending_;
  size_t pendingOff_ = 0;
  uint64_t totalWireBytes_ = 0;
  uint64_t hash_ = 1469598103934665603ULL;
  uint8_t flags_ = 0;
  uint32_t fileCount_ = 0;
  std::string summary_;
  bool finished_ = false;
  bool failed_ = false;
  std::string lastError_;
};

// Streaming decoder for "OSCB" v1 format: writes received files directly to disk (~48KB RAM).
class ClipStreamDecoder {
 public:
  ClipStreamDecoder() = default;
  ~ClipStreamDecoder() { reset(); }
  ClipStreamDecoder(const ClipStreamDecoder&) = delete;
  ClipStreamDecoder& operator=(const ClipStreamDecoder&) = delete;

  // If receiveRootUtf8 is empty, files are collected into memory (for NullClipboard/tests).
  bool begin(uint32_t transferId, uint64_t totalBytes, size_t maxBytes,
             const std::string& receiveRootUtf8, std::string& err);
  bool checkAndAdvanceSeq(uint32_t seq, std::string& err);
  bool feed(const uint8_t* data, size_t len, std::string& err);
  bool finish(uint64_t expectedHash, ClipboardContent& outContent, std::string& err,
              bool verifyHash = true);
  void reset();

  bool active() const { return active_; }
  uint32_t transferId() const { return transferId_; }
  uint64_t bytesReceived() const { return bytesReceived_; }
  uint64_t totalBytes() const { return totalBytes_; }

 private:
  enum class Stage { FileHeader, ItemHeader, ItemName, ItemData, Done };
  bool openDiskOutput(const std::string& relPath, bool isDir, std::string& err);
  void closeDiskOutput();

  bool active_ = false;
  uint32_t transferId_ = 0;
  uint32_t expectedSeq_ = 0;
  uint64_t totalBytes_ = 0;
  uint64_t bytesReceived_ = 0;
  size_t maxBytes_ = 0;
  uint64_t hash_ = 1469598103934665603ULL;
  std::string receiveRoot_;
  std::string receiveDir_;
  std::shared_ptr<ClipReceiveDirLease> dirLease_;
  bool streamToDisk_ = false;

  Stage stage_ = Stage::FileHeader;
  std::vector<uint8_t> hdrBuf_;
  uint32_t itemCount_ = 0;
  uint32_t itemsDone_ = 0;
  uint8_t curKind_ = 0;
  uint32_t curNameLen_ = 0;
  uint32_t curDataLen_ = 0;
  uint32_t curDataRead_ = 0;
  std::string curName_;
  std::vector<uint8_t> curMemData_;
  std::ofstream curOutFile_;
  bool curFileWritable_ = false;

  ClipboardContent result_;
  std::vector<std::string> topLevel_;
  std::unordered_set<std::string> topLevelSet_;
  size_t failedFiles_ = 0;
};

// Legacy reassembler for MsgType::Clipboard (kept for backward compatibility & tests).
class ClipAssembler {
 public:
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
