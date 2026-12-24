#include "Clipboard.h"
#include "Protocol.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <system_error>

namespace fs = std::filesystem;

namespace osyn {
namespace {

constexpr uint8_t kKindText = 1;
constexpr uint8_t kKindImage = 2;
constexpr uint8_t kKindDir = 3;
constexpr uint8_t kKindFile = 4;
constexpr uint8_t kBlobVersion = 1;

void put32(std::vector<uint8_t>& o, uint32_t v) {
  o.push_back(uint8_t(v >> 24)); o.push_back(uint8_t(v >> 16));
  o.push_back(uint8_t(v >> 8));  o.push_back(uint8_t(v));
}
uint32_t readBE32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
bool get32(const std::vector<uint8_t>& b, size_t& off, uint32_t& v) {
  if (off + 4 > b.size()) return false;
  v = readBE32(b.data() + off);
  off += 4;
  return true;
}
void putItem(std::vector<uint8_t>& o, uint8_t kind, const std::string& name, const uint8_t* data, size_t n) {
  o.push_back(kind);
  put32(o, uint32_t(name.size()));
  o.insert(o.end(), name.begin(), name.end());
  put32(o, uint32_t(n));
  if (n) o.insert(o.end(), data, data + n);
}

fs::path u8(const std::string& s) { return fs::u8path(s); }

bool readWholeFile(const fs::path& p, std::vector<uint8_t>& out) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return false;
  in.seekg(0, std::ios::end);
  std::streamoff n = in.tellg();
  if (n < 0) return false;
  in.seekg(0, std::ios::beg);
  out.resize(size_t(n));
  if (n > 0 && !in.read(reinterpret_cast<char*>(out.data()), n)) return false;
  return true;
}

bool isReservedWinName(const std::string& comp) {
  std::string base = comp.substr(0, comp.find('.'));
  for (auto& ch : base) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  static const std::set<std::string> kReserved = {
      "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
      "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
  return kReserved.count(base) != 0;
}

inline void fnvUpdate(uint64_t& h, const uint8_t* p, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    h ^= p[i];
    h *= 1099511628211ULL;
  }
}

}  // namespace

size_t ClipboardContent::byteSize() const {
  size_t n = text.size() + image.size();
  for (auto& f : files) n += f.relPath.size() + f.data.size();
  return n;
}

std::string formatBytes(uint64_t n) {
  char buf[64];
  if (n < 1024) std::snprintf(buf, sizeof(buf), "%lluB", static_cast<unsigned long long>(n));
  else if (n < 1024ULL * 1024) std::snprintf(buf, sizeof(buf), "%.1fKB", double(n) / 1024.0);
  else if (n < 1024ULL * 1024 * 1024) std::snprintf(buf, sizeof(buf), "%.1fMB", double(n) / (1024.0 * 1024.0));
  else std::snprintf(buf, sizeof(buf), "%.2fGB", double(n) / (1024.0 * 1024.0 * 1024.0));
  return buf;
}

std::string ClipboardContent::summary() const {
  std::string s;
  auto add = [&](const std::string& part) { if (!s.empty()) s += ", "; s += part; };
  if (!text.empty()) add("text " + formatBytes(text.size()));
  if (!image.empty()) add("image " + formatBytes(image.size()));
  if (!files.empty()) {
    size_t nFiles = 0;
    uint64_t bytes = 0;
    for (auto& f : files) if (!f.isDir) { ++nFiles; bytes += f.data.size(); }
    add(std::to_string(nFiles) + " file(s) " + formatBytes(bytes));
  } else if (!filePaths.empty()) {
    add(std::to_string(filePaths.size()) + " path(s)");
  }
  return s.empty() ? "empty" : s;
}

std::vector<uint8_t> serializeClipboard(const ClipboardContent& c) {
  std::vector<uint8_t> o;
  o.reserve(c.byteSize() + 64 + c.files.size() * 9);
  o.push_back('O'); o.push_back('S'); o.push_back('C'); o.push_back('B');
  o.push_back(kBlobVersion);
  uint32_t count = uint32_t((c.text.empty() ? 0 : 1) + (c.image.empty() ? 0 : 1) + c.files.size());
  put32(o, count);
  if (!c.text.empty()) putItem(o, kKindText, "", reinterpret_cast<const uint8_t*>(c.text.data()), c.text.size());
  if (!c.image.empty()) putItem(o, kKindImage, "", c.image.data(), c.image.size());
  for (auto& f : c.files) {
    putItem(o, f.isDir ? kKindDir : kKindFile, f.relPath, f.data.data(), f.isDir ? 0 : f.data.size());
  }
  return o;
}

bool deserializeClipboard(const std::vector<uint8_t>& b, ClipboardContent& out) {
  out = ClipboardContent{};
  if (b.size() < 9 || b[0] != 'O' || b[1] != 'S' || b[2] != 'C' || b[3] != 'B' || b[4] != kBlobVersion) return false;
  size_t off = 5;
  uint32_t count = 0;
  if (!get32(b, off, count)) return false;
  for (uint32_t i = 0; i < count; ++i) {
    if (off + 1 > b.size()) return false;
    uint8_t kind = b[off++];
    uint32_t nameLen = 0, dataLen = 0;
    if (!get32(b, off, nameLen) || off + nameLen > b.size()) return false;
    std::string name(reinterpret_cast<const char*>(b.data() + off), nameLen);
    off += nameLen;
    if (!get32(b, off, dataLen) || off + dataLen > b.size()) return false;
    const uint8_t* d = b.data() + off;
    off += dataLen;
    switch (kind) {
      case kKindText: out.text.assign(reinterpret_cast<const char*>(d), dataLen); break;
      case kKindImage: out.image.assign(d, d + dataLen); break;
      case kKindDir: out.files.push_back(ClipFileEntry{name, true, {}}); break;
      case kKindFile: out.files.push_back(ClipFileEntry{name, false, std::vector<uint8_t>(d, d + dataLen)}); break;
      default: break;
    }
  }
  return true;
}

uint64_t hashBytes(const std::vector<uint8_t>& b) {
  uint64_t h = 1469598103934665603ULL;
  fnvUpdate(h, b.data(), b.size());
  return h;
}

std::string normalizeNewlinesLF(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\r') {
      o.push_back('\n');
      if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
    } else {
      o.push_back(s[i]);
    }
  }
  return o;
}

std::string toCRLF(const std::string& s) {
  std::string lf = normalizeNewlinesLF(s);
  std::string o;
  o.reserve(lf.size() + lf.size() / 16 + 2);
  for (char c : lf) {
    if (c == '\n') o.push_back('\r');
    o.push_back(c);
  }
  return o;
}

bool scanClipboardFiles(const std::vector<std::string>& paths, size_t maxBytes,
                        std::vector<ClipFileRef>& out, uint64_t& totalPayloadBytes, std::string& err) {
  out.clear();
  totalPayloadBytes = 0;
  std::error_code ec;

  auto addFileRef = [&](const fs::path& p, const std::string& rel) -> bool {
    std::error_code fec;
    uintmax_t sz = fs::file_size(p, fec);
    if (fec) return true;
    if (sz > 0xFFFFFFFFu || totalPayloadBytes + uint64_t(sz) + rel.size() > uint64_t(maxBytes)) {
      err = "copied files exceed the clipboard size limit (" + formatBytes(maxBytes) + "), not synced";
      return false;
    }
    totalPayloadBytes += uint64_t(sz) + rel.size();
    out.push_back(ClipFileRef{rel, p.u8string(), false, uint64_t(sz)});
    return true;
  };

  for (const auto& ps : paths) {
    fs::path p = u8(ps);
    fs::file_status st = fs::symlink_status(p, ec);
    if (ec || fs::is_symlink(st)) { ec.clear(); continue; }
    std::string name = p.filename().u8string();
    if (name.empty() || name == ".") name = p.parent_path().filename().u8string();
    if (name.empty()) continue;
    if (fs::is_directory(st)) {
      out.push_back(ClipFileRef{name, "", true, 0});
      fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end;
      if (ec) { ec.clear(); continue; }
      for (; it != end; it.increment(ec)) {
        if (ec) { ec.clear(); break; }
        const fs::directory_entry& de = *it;
        std::error_code sec;
        fs::file_status es = de.symlink_status(sec);
        if (sec || fs::is_symlink(es)) {
          if (fs::is_symlink(es)) it.disable_recursion_pending();
          continue;
        }
        std::string rel = name + "/" + de.path().lexically_relative(p).generic_u8string();
        if (fs::is_directory(es)) {
          out.push_back(ClipFileRef{rel, "", true, 0});
        } else if (fs::is_regular_file(es)) {
          if (!addFileRef(de.path(), rel)) return false;
        }
      }
    } else if (fs::is_regular_file(st)) {
      if (!addFileRef(p, name)) return false;
    }
  }
  return true;
}

bool collectClipboardFiles(const std::vector<std::string>& paths, size_t maxBytes,
                           std::vector<ClipFileEntry>& out, std::string& err) {
  std::vector<ClipFileRef> refs;
  uint64_t totalBytes = 0;
  if (!scanClipboardFiles(paths, maxBytes, refs, totalBytes, err)) return false;
  for (const auto& r : refs) {
    if (r.isDir) {
      out.push_back(ClipFileEntry{r.relPath, true, {}});
    } else {
      ClipFileEntry e{r.relPath, false, {}};
      if (!readWholeFile(u8(r.absPath), e.data)) continue;
      out.push_back(std::move(e));
    }
  }
  return true;
}

std::string sanitizeClipRelPath(const std::string& rel) {
  std::string s = rel;
  std::replace(s.begin(), s.end(), '\\', '/');
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= s.size()) {
    size_t slash = s.find('/', start);
    std::string comp = s.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    start = (slash == std::string::npos) ? s.size() + 1 : slash + 1;
    if (comp.empty() || comp == ".") continue;
    if (comp == "..") return "";
    for (auto& ch : comp) {
      unsigned char u = static_cast<unsigned char>(ch);
      if (u < 0x20 || ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '|' || ch == '?' || ch == '*') ch = '_';
    }
    while (!comp.empty() && (comp.back() == ' ' || comp.back() == '.')) comp.pop_back();
    if (comp.empty()) comp = "_";
    if (isReservedWinName(comp)) comp = "_" + comp;
    parts.push_back(comp);
  }
  std::string outPath;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i) outPath += '/';
    outPath += parts[i];
  }
  return outPath;
}

std::string defaultClipboardReceiveRoot() {
  std::error_code ec;
  fs::path t = fs::temp_directory_path(ec);
  if (ec || t.empty()) t = fs::current_path(ec);
  return (t / "OpenSynergy-Clipboard").u8string();
}

std::string defaultDragDropReceiveRoot() {
  std::error_code ec;
  fs::path t = fs::temp_directory_path(ec);
  if (ec || t.empty()) t = fs::current_path(ec);
  return (t / "OpenSynergy-Drops").u8string();
}

bool prepareClipboardReceiveDir(const std::string& receiveRoot, std::string& outDirUtf8, std::string& err) {
  std::error_code ec;
  fs::path root = u8(receiveRoot);
  fs::create_directories(root, ec);
  if (ec) { err = "cannot create clipboard folder " + receiveRoot; return false; }

  std::vector<fs::path> old;
  for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
    std::string n = it->path().filename().u8string();
    if (n.rfind("clip-", 0) == 0 && it->is_directory(ec)) old.push_back(it->path());
  }
  ec.clear();
  std::sort(old.begin(), old.end());
  while (old.size() > 1) {
    fs::remove_all(old.front(), ec);
    ec.clear();
    old.erase(old.begin());
  }

  static unsigned counter = 0;
  long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::system_clock::now().time_since_epoch()).count();
  char name[64];
  std::snprintf(name, sizeof(name), "clip-%016lld-%04u", ms, (++counter) % 10000);
  fs::path dir = root / name;
  fs::create_directories(dir, ec);
  if (ec) { err = "cannot create clipboard folder"; return false; }
  outDirUtf8 = dir.u8string();
  return true;
}

bool materializeClipboardFiles(const std::vector<ClipFileEntry>& files, const std::string& receiveRoot,
                               std::vector<std::string>& topLevel, std::string& err) {
  topLevel.clear();
  std::string dirUtf8;
  if (!prepareClipboardReceiveDir(receiveRoot, dirUtf8, err)) return false;
  fs::path dir = u8(dirUtf8);
  std::error_code ec;

  std::set<std::string> seenTop;
  size_t failed = 0;
  for (const auto& f : files) {
    std::string rel = sanitizeClipRelPath(f.relPath);
    if (rel.empty()) { ++failed; continue; }
    fs::path target = dir / u8(rel);
    if (f.isDir) {
      fs::create_directories(target, ec);
      if (ec) { ++failed; ec.clear(); continue; }
    } else {
      fs::create_directories(target.parent_path(), ec);
      ec.clear();
      std::ofstream o(target, std::ios::binary | std::ios::trunc);
      if (!o) { ++failed; continue; }
      if (!f.data.empty()) o.write(reinterpret_cast<const char*>(f.data.data()), std::streamsize(f.data.size()));
      if (!o) { ++failed; continue; }
    }
    std::string top = rel.substr(0, rel.find('/'));
    if (seenTop.insert(top).second) topLevel.push_back((dir / u8(top)).u8string());
  }
  if (failed) err = std::to_string(failed) + " clipboard file(s) could not be written";
  return !topLevel.empty();
}

// ---- ClipStreamEncoder ----
void ClipStreamEncoder::appendPending(const uint8_t* p, size_t n) {
  if (n) pending_.insert(pending_.end(), p, p + n);
}

void ClipStreamEncoder::finalizePlan() {
  itemIdx_ = 0;
  itemHeaderSent_ = false;
  itemBytesSent_ = 0;
  pending_.clear();
  pendingOff_ = 0;
  hash_ = 1469598103934665603ULL;
  finished_ = items_.empty();

  // Compute exact wire size: "OSCB"(4) + ver(1) + count(4) + sum(1 + 4 + name + 4 + dataLen).
  totalWireBytes_ = 9;
  for (const auto& it : items_) {
    totalWireBytes_ += 1 + 4 + it.name.size() + 4 + it.dataLen;
  }
  uint8_t hdr[9] = {'O', 'S', 'C', 'B', kBlobVersion, 0, 0, 0, 0};
  uint32_t cnt = uint32_t(items_.size());
  hdr[5] = uint8_t(cnt >> 24);
  hdr[6] = uint8_t(cnt >> 16);
  hdr[7] = uint8_t(cnt >> 8);
  hdr[8] = uint8_t(cnt);
  if (!finished_) appendPending(hdr, 9);
}

bool ClipStreamEncoder::initFromFiles(const std::vector<std::string>& paths, size_t maxBytes, std::string& err) {
  items_.clear();
  flags_ = 0;
  fileCount_ = 0;
  std::vector<ClipFileRef> refs;
  uint64_t totalPayload = 0;
  if (!scanClipboardFiles(paths, maxBytes, refs, totalPayload, err)) return false;
  if (refs.empty()) return false;

  uint64_t fileBytes = 0;
  for (const auto& r : refs) {
    Item it;
    it.kind = r.isDir ? kKindDir : kKindFile;
    it.name = r.relPath;
    it.absPath = r.absPath;
    it.dataLen = r.isDir ? 0 : r.size;
    if (!r.isDir) {
      ++fileCount_;
      fileBytes += r.size;
    }
    items_.push_back(std::move(it));
  }
  flags_ = kClipFlagFiles;
  summary_ = std::to_string(fileCount_) + " file(s) " + formatBytes(fileBytes);
  finalizePlan();
  if (totalWireBytes_ > uint64_t(maxBytes)) {
    err = "copied files exceed the clipboard size limit (" + formatBytes(maxBytes) + "), not synced";
    items_.clear();
    finished_ = true;
    return false;
  }
  return true;
}

bool ClipStreamEncoder::initFromContent(const ClipboardContent& content, size_t maxBytes, std::string& err) {
  items_.clear();
  flags_ = 0;
  fileCount_ = 0;

  if (!content.filePaths.empty()) {
    return initFromFiles(content.filePaths, maxBytes, err);
  }

  std::string sum;
  auto addSum = [&](const std::string& part) { if (!sum.empty()) sum += ", "; sum += part; };
  if (!content.text.empty()) {
    Item it;
    it.kind = kKindText;
    it.memData.assign(content.text.begin(), content.text.end());
    it.dataLen = it.memData.size();
    items_.push_back(std::move(it));
    flags_ |= kClipFlagText;
    addSum("text " + formatBytes(content.text.size()));
  }
  if (!content.image.empty()) {
    Item it;
    it.kind = kKindImage;
    it.memData = content.image;
    it.dataLen = it.memData.size();
    items_.push_back(std::move(it));
    flags_ |= kClipFlagImage;
    addSum("image " + formatBytes(content.image.size()));
  }
  uint64_t fbytes = 0;
  for (const auto& f : content.files) {
    Item it;
    it.kind = f.isDir ? kKindDir : kKindFile;
    it.name = f.relPath;
    if (!f.isDir) {
      it.memData = f.data;
      it.dataLen = f.data.size();
      ++fileCount_;
      fbytes += f.data.size();
    }
    items_.push_back(std::move(it));
    flags_ |= kClipFlagFiles;
  }
  if (fileCount_ > 0 || (flags_ & kClipFlagFiles)) {
    addSum(std::to_string(fileCount_) + " file(s) " + formatBytes(fbytes));
  }
  summary_ = sum.empty() ? "empty" : sum;
  if (items_.empty()) { finished_ = true; return false; }

  finalizePlan();
  if (totalWireBytes_ > uint64_t(maxBytes)) {
    err = "clipboard content (" + formatBytes(totalWireBytes_) + ") exceeds the size limit (" +
          formatBytes(maxBytes) + "), not synced";
    items_.clear();
    finished_ = true;
    return false;
  }
  return true;
}

bool ClipStreamEncoder::nextChunk(std::vector<uint8_t>& out, size_t maxChunk) {
  out.clear();
  if (finished_) return false;
  out.reserve(maxChunk);

  while (out.size() < maxChunk) {
    if (pendingOff_ < pending_.size()) {
      size_t take = std::min(maxChunk - out.size(), pending_.size() - pendingOff_);
      out.insert(out.end(), pending_.data() + pendingOff_, pending_.data() + pendingOff_ + take);
      pendingOff_ += take;
      if (pendingOff_ == pending_.size()) {
        pending_.clear();
        pendingOff_ = 0;
      }
      continue;
    }
    if (itemIdx_ >= items_.size()) {
      finished_ = true;
      break;
    }

    Item& it = items_[itemIdx_];
    if (!itemHeaderSent_) {
      std::vector<uint8_t> hdr;
      hdr.reserve(9 + it.name.size());
      hdr.push_back(it.kind);
      put32(hdr, uint32_t(it.name.size()));
      hdr.insert(hdr.end(), it.name.begin(), it.name.end());
      put32(hdr, uint32_t(it.dataLen));
      appendPending(hdr.data(), hdr.size());
      itemHeaderSent_ = true;
      itemBytesSent_ = 0;
      if (!it.absPath.empty() && it.dataLen > 0) {
        curFile_.close();
        curFile_.open(u8(it.absPath), std::ios::binary);
      }
      continue;
    }

    if (itemBytesSent_ >= it.dataLen) {
      if (curFile_.is_open()) curFile_.close();
      ++itemIdx_;
      itemHeaderSent_ = false;
      itemBytesSent_ = 0;
      continue;
    }

    size_t want = size_t(std::min<uint64_t>(maxChunk - out.size(), it.dataLen - itemBytesSent_));
    if (!it.absPath.empty()) {
      size_t oldSz = out.size();
      out.resize(oldSz + want);
      size_t got = 0;
      if (curFile_.is_open()) {
        curFile_.read(reinterpret_cast<char*>(out.data() + oldSz), std::streamsize(want));
        got = size_t(curFile_.gcount());
      }
      if (got < want) {
        // File shrunk concurrently while streaming: zero-pad remaining planned bytes so stream stays framed.
        std::memset(out.data() + oldSz + got, 0, want - got);
      }
      itemBytesSent_ += want;
    } else {
      out.insert(out.end(), it.memData.data() + size_t(itemBytesSent_),
                 it.memData.data() + size_t(itemBytesSent_) + want);
      itemBytesSent_ += want;
    }
  }

  if (!out.empty()) {
    fnvUpdate(hash_, out.data(), out.size());
    return true;
  }
  return false;
}

// ---- ClipStreamDecoder ----
void ClipStreamDecoder::closeDiskOutput() {
  if (curOutFile_.is_open()) {
    curOutFile_.flush();
    curOutFile_.close();
  }
  curFileWritable_ = false;
}

void ClipStreamDecoder::reset() {
  closeDiskOutput();
  active_ = false;
  transferId_ = 0;
  totalBytes_ = 0;
  bytesReceived_ = 0;
  hash_ = 1469598103934665603ULL;
  receiveDir_.clear();
  stage_ = Stage::FileHeader;
  hdrBuf_.clear();
  itemCount_ = 0;
  itemsDone_ = 0;
  curKind_ = 0;
  curNameLen_ = 0;
  curDataLen_ = 0;
  curDataRead_ = 0;
  curName_.clear();
  curMemData_.clear();
  result_ = ClipboardContent{};
  topLevel_.clear();
  failedFiles_ = 0;
}

bool ClipStreamDecoder::begin(uint32_t transferId, uint64_t totalBytes, size_t maxBytes,
                              const std::string& receiveRootUtf8, std::string& err) {
  reset();
  if (totalBytes == 0 || totalBytes > uint64_t(maxBytes)) {
    if (totalBytes > uint64_t(maxBytes)) {
      err = "incoming clipboard (" + formatBytes(totalBytes) + ") exceeds the size limit (" +
            formatBytes(maxBytes) + "), ignored";
    }
    return false;
  }
  active_ = true;
  transferId_ = transferId;
  totalBytes_ = totalBytes;
  maxBytes_ = maxBytes;
  receiveRoot_ = receiveRootUtf8;
  streamToDisk_ = !receiveRootUtf8.empty();
  return true;
}

bool ClipStreamDecoder::openDiskOutput(const std::string& relPath, bool isDir, std::string& err) {
  closeDiskOutput();
  if (receiveDir_.empty()) {
    if (!prepareClipboardReceiveDir(receiveRoot_, receiveDir_, err)) {
      ++failedFiles_;
      return false;
    }
  }
  std::string rel = sanitizeClipRelPath(relPath);
  if (rel.empty()) {
    ++failedFiles_;
    return false;
  }
  fs::path dir = u8(receiveDir_);
  fs::path target = dir / u8(rel);
  std::error_code ec;
  if (isDir) {
    fs::create_directories(target, ec);
    if (ec) { ++failedFiles_; return false; }
  } else {
    fs::create_directories(target.parent_path(), ec);
    ec.clear();
    curOutFile_.open(target, std::ios::binary | std::ios::trunc);
    if (!curOutFile_) { ++failedFiles_; return false; }
    curFileWritable_ = true;
  }
  std::string top = rel.substr(0, rel.find('/'));
  std::string topAbs = (dir / u8(top)).u8string();
  if (std::find(topLevel_.begin(), topLevel_.end(), topAbs) == topLevel_.end()) {
    topLevel_.push_back(topAbs);
  }
  return true;
}

bool ClipStreamDecoder::feed(const uint8_t* data, size_t len, std::string& err) {
  if (!active_) return false;
  if (bytesReceived_ + len > totalBytes_) {
    err = "clipboard stream exceeded declared length";
    reset();
    return false;
  }
  fnvUpdate(hash_, data, len);
  bytesReceived_ += len;

  size_t off = 0;
  while (off < len) {
    switch (stage_) {
      case Stage::FileHeader: {
        size_t need = 9 - hdrBuf_.size();
        size_t take = std::min(need, len - off);
        hdrBuf_.insert(hdrBuf_.end(), data + off, data + off + take);
        off += take;
        if (hdrBuf_.size() == 9) {
          if (hdrBuf_[0] != 'O' || hdrBuf_[1] != 'S' || hdrBuf_[2] != 'C' ||
              hdrBuf_[3] != 'B' || hdrBuf_[4] != kBlobVersion) {
            err = "malformed clipboard stream header";
            reset();
            return false;
          }
          itemCount_ = readBE32(hdrBuf_.data() + 5);
          hdrBuf_.clear();
          stage_ = (itemCount_ == 0) ? Stage::Done : Stage::ItemHeader;
        }
        break;
      }
      case Stage::ItemHeader: {
        size_t need = 5 - hdrBuf_.size();
        size_t take = std::min(need, len - off);
        hdrBuf_.insert(hdrBuf_.end(), data + off, data + off + take);
        off += take;
        if (hdrBuf_.size() == 5) {
          curKind_ = hdrBuf_[0];
          curNameLen_ = readBE32(hdrBuf_.data() + 1);
          hdrBuf_.clear();
          if (curNameLen_ > 65536) {
            err = "clipboard item name too long";
            reset();
            return false;
          }
          curName_.clear();
          curName_.reserve(curNameLen_);
          stage_ = Stage::ItemName;
        }
        break;
      }
      case Stage::ItemName: {
        if (curName_.size() < curNameLen_) {
          size_t need = curNameLen_ - curName_.size();
          size_t take = std::min(need, len - off);
          curName_.append(reinterpret_cast<const char*>(data + off), take);
          off += take;
          break;
        }
        // Now read 4-byte dataLen
        size_t need = 4 - hdrBuf_.size();
        size_t take = std::min(need, len - off);
        hdrBuf_.insert(hdrBuf_.end(), data + off, data + off + take);
        off += take;
        if (hdrBuf_.size() == 4) {
          curDataLen_ = readBE32(hdrBuf_.data());
          hdrBuf_.clear();
          curDataRead_ = 0;
          curMemData_.clear();
          if (curKind_ == kKindDir) {
            if (streamToDisk_) openDiskOutput(curName_, true, err);
            else result_.files.push_back(ClipFileEntry{curName_, true, {}});
          } else if (curKind_ == kKindFile && streamToDisk_) {
            openDiskOutput(curName_, false, err);
          } else if (curKind_ == kKindText || curKind_ == kKindImage || (curKind_ == kKindFile && !streamToDisk_)) {
            if (curDataLen_ <= maxBytes_) curMemData_.reserve(curDataLen_);
          }
          if (curDataLen_ == 0) {
            closeDiskOutput();
            if (curKind_ == kKindFile && !streamToDisk_) {
              result_.files.push_back(ClipFileEntry{curName_, false, {}});
            }
            ++itemsDone_;
            stage_ = (itemsDone_ >= itemCount_) ? Stage::Done : Stage::ItemHeader;
          } else {
            stage_ = Stage::ItemData;
          }
        }
        break;
      }
      case Stage::ItemData: {
        size_t rem = curDataLen_ - curDataRead_;
        size_t take = std::min(rem, len - off);
        if (curKind_ == kKindFile && streamToDisk_) {
          if (curFileWritable_ && take > 0) {
            curOutFile_.write(reinterpret_cast<const char*>(data + off), std::streamsize(take));
            if (!curOutFile_) {
              curFileWritable_ = false;
              ++failedFiles_;
            }
          }
        } else if (curKind_ == kKindText || curKind_ == kKindImage || (curKind_ == kKindFile && !streamToDisk_)) {
          curMemData_.insert(curMemData_.end(), data + off, data + off + take);
        }
        curDataRead_ += uint32_t(take);
        off += take;
        if (curDataRead_ >= curDataLen_) {
          closeDiskOutput();
          if (curKind_ == kKindText) {
            result_.text.assign(reinterpret_cast<const char*>(curMemData_.data()), curMemData_.size());
          } else if (curKind_ == kKindImage) {
            result_.image = std::move(curMemData_);
          } else if (curKind_ == kKindFile && !streamToDisk_) {
            result_.files.push_back(ClipFileEntry{curName_, false, std::move(curMemData_)});
          }
          curMemData_.clear();
          ++itemsDone_;
          stage_ = (itemsDone_ >= itemCount_) ? Stage::Done : Stage::ItemHeader;
        }
        break;
      }
      case Stage::Done:
        off = len;
        break;
    }
  }
  return true;
}

bool ClipStreamDecoder::finish(uint64_t expectedHash, ClipboardContent& outContent, std::string& err) {
  closeDiskOutput();
  bool ok = active_ && stage_ == Stage::Done && bytesReceived_ == totalBytes_ &&
            (expectedHash == 0 || expectedHash == hash_);
  if (!ok) {
    err = "clipboard stream incomplete or hash mismatch";
    reset();
    return false;
  }
  if (!topLevel_.empty()) {
    result_.filePaths = std::move(topLevel_);
  }
  if (failedFiles_ > 0) {
    err = std::to_string(failedFiles_) + " clipboard file(s) could not be written";
  }
  outContent = std::move(result_);
  active_ = false;
  return !outContent.empty();
}

// ---- Legacy ClipAssembler ----
void ClipAssembler::reset() {
  active_ = false;
  id_ = 0;
  total_ = 0;
  buf_.clear();
  buf_.shrink_to_fit();
}

bool ClipAssembler::feed(const std::vector<uint8_t>& payload, size_t maxBytes, std::vector<uint8_t>& out,
                         std::string& err) {
  Reader r(payload);
  uint32_t id = 0, total = 0, offset = 0;
  if (!r.u32(id) || !r.u32(total) || !r.u32(offset)) { reset(); return false; }
  size_t n = r.remaining();
  if (hasRejected_ && id == rejectedId_) return false;
  if (offset == 0) {
    if (size_t(total) > maxBytes || total == 0) {
      reset();
      hasRejected_ = true;
      rejectedId_ = id;
      if (total) err = "incoming clipboard (" + formatBytes(total) + ") exceeds the size limit (" +
                       formatBytes(maxBytes) + "), ignored";
      return false;
    }
    reset();
    active_ = true;
    id_ = id;
    total_ = total;
    buf_.reserve(total);
  } else if (!active_ || id != id_ || total != total_ || size_t(offset) != buf_.size()) {
    reset();
    return false;
  }
  if (buf_.size() + n > total_) { reset(); return false; }
  buf_.insert(buf_.end(), r.cur(), r.cur() + n);
  if (buf_.size() == total_) {
    out.swap(buf_);
    active_ = false;
    buf_.clear();
    return true;
  }
  return false;
}

}  // namespace osyn
