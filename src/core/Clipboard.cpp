#include "Clipboard.h"
#include "Protocol.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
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
bool get32(const std::vector<uint8_t>& b, size_t& off, uint32_t& v) {
  if (off + 4 > b.size()) return false;
  v = (uint32_t(b[off]) << 24) | (uint32_t(b[off + 1]) << 16) | (uint32_t(b[off + 2]) << 8) | b[off + 3];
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

}  // namespace

size_t ClipboardContent::byteSize() const {
  size_t n = text.size() + image.size();
  for (auto& f : files) n += f.relPath.size() + f.data.size();
  return n;
}

std::string formatBytes(size_t n) {
  char buf[64];
  if (n < 1024) std::snprintf(buf, sizeof(buf), "%uB", unsigned(n));
  else if (n < 1024 * 1024) std::snprintf(buf, sizeof(buf), "%.1fKB", double(n) / 1024.0);
  else std::snprintf(buf, sizeof(buf), "%.1fMB", double(n) / (1024.0 * 1024.0));
  return buf;
}

std::string ClipboardContent::summary() const {
  std::string s;
  auto add = [&](const std::string& part) { if (!s.empty()) s += ", "; s += part; };
  if (!text.empty()) add("text " + formatBytes(text.size()));
  if (!image.empty()) add("image " + formatBytes(image.size()));
  if (!files.empty()) {
    size_t nFiles = 0, bytes = 0;
    for (auto& f : files) if (!f.isDir) { ++nFiles; bytes += f.data.size(); }
    add(std::to_string(nFiles) + " file(s) " + formatBytes(bytes));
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
      default: break;  // unknown kinds are skipped for forward compatibility
    }
  }
  return true;
}

uint64_t hashBytes(const std::vector<uint8_t>& b) {
  uint64_t h = 1469598103934665603ULL;
  for (uint8_t c : b) { h ^= c; h *= 1099511628211ULL; }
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

bool collectClipboardFiles(const std::vector<std::string>& paths, size_t maxBytes,
                           std::vector<ClipFileEntry>& out, std::string& err) {
  size_t total = 0;
  std::error_code ec;
  auto addFile = [&](const fs::path& p, const std::string& rel) -> bool {
    std::error_code fec;
    uintmax_t sz = fs::file_size(p, fec);
    if (fec) return true;  // unreadable: skip silently
    if (total + size_t(sz) + rel.size() > maxBytes) {
      err = "copied files exceed the clipboard size limit (" + formatBytes(maxBytes) + "), not synced";
      return false;
    }
    ClipFileEntry e{rel, false, {}};
    if (!readWholeFile(p, e.data)) return true;
    total += e.data.size() + rel.size();
    out.push_back(std::move(e));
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
      out.push_back(ClipFileEntry{name, true, {}});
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
          out.push_back(ClipFileEntry{rel, true, {}});
        } else if (fs::is_regular_file(es)) {
          if (!addFile(de.path(), rel)) return false;
        }
      }
    } else if (fs::is_regular_file(st)) {
      if (!addFile(p, name)) return false;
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

bool materializeClipboardFiles(const std::vector<ClipFileEntry>& files, const std::string& receiveRoot,
                               std::vector<std::string>& topLevel, std::string& err) {
  topLevel.clear();
  std::error_code ec;
  fs::path root = u8(receiveRoot);
  fs::create_directories(root, ec);
  if (ec) { err = "cannot create clipboard folder " + receiveRoot; return false; }

  // Keep only the most recent previous transfer (it may still be mid-paste).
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
    reset();  // superseded or out-of-order transfer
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
