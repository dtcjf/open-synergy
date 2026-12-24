#pragma once
#include "Clipboard.h"
#include "Types.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace osyn {

class Engine;

struct IScreenInfo {
  virtual ~IScreenInfo() = default;
  virtual int width() const = 0;
  virtual int height() const = 0;
  virtual bool cursorPos(int& x, int& y) const = 0;  // virtual desktop coords, top-left origin
  // Multi-monitor geometry (P2). Defaults to single primary monitor at (0,0).
  virtual MonitorRect virtualBounds() const { return MonitorRect{0, 0, width(), height(), true}; }
  virtual std::vector<MonitorRect> monitors() const { return {virtualBounds()}; }
};

struct IInputInjector {
  virtual ~IInputInjector() = default;
  virtual void moveTo(int x, int y) = 0;                 // absolute, virtual-bounds-relative pixels
  virtual void button(int which, bool down) = 0;         // 1=left 2=right 3=middle 4=x1 5=x2
  virtual void wheel(int dx, int dy) = 0;                // notches (+right, +up)
  virtual void wheelSmooth(int dx120, int dy120) {       // 1/120th notch high-res scroll
    smoothRemX_ += dx120;
    smoothRemY_ += dy120;
    int nx = smoothRemX_ / 120;
    int ny = smoothRemY_ / 120;
    smoothRemX_ -= nx * 120;
    smoothRemY_ -= ny * 120;
    if (nx != 0 || ny != 0) wheel(nx, ny);
  }
  virtual void key(uint16_t hid, bool down) = 0;
  virtual void keyUnicode(uint32_t codepoint, bool down) { (void)codepoint; (void)down; }
  virtual void releaseAll() = 0;
  virtual void warpLocal(int x, int y) { moveTo(x, y); }
  // Server-side remote capture transitions (hide + park cursor while controlling client).
  virtual void beginRemoteCapture(int parkX, int parkY) { warpLocal(parkX, parkY); }
  virtual void endRemoteCapture(int returnX, int returnY) { warpLocal(returnX, returnY); }
  // Synchronized recenter warp while remote capture is still active (no-op if already ended).
  virtual void recenterRemotePark(int parkX, int parkY) { warpLocal(parkX, parkY); }
  // Wake display/screensaver when focus enters this client (P2).
  virtual void wakeDisplay() {}
  // Synchronize the injector thread to the currently active input desktop (Windows Winlogon/UAC).
  virtual void syncActiveDesktop() {}
  // Brief visual highlight at cursor entry point (P3).
  virtual void showSwitchCue(int x, int y) { (void)x; (void)y; }
  // Notify user / OS after cross-machine drag-and-drop files arrive (P3).
  virtual void notifyDroppedFiles(const std::vector<std::string>& paths, int x, int y) {
    (void)paths; (void)x; (void)y;
  }
  // Verify OS permissions for injection (e.g. macOS Accessibility for client).
  virtual bool checkPermission(std::string& reason) const { (void)reason; return true; }

 protected:
  int smoothRemX_ = 0;
  int smoothRemY_ = 0;
};

struct IInputCapture {
  virtual ~IInputCapture() = default;
  virtual bool start() = 0;  // false if permission/toolchain unavailable
  virtual void stop() = 0;
};

// System clipboard access. All calls are made from the engine's single
// clipboard worker thread (Windows needs a thread-affine owner window).
struct IClipboard {
  virtual ~IClipboard() = default;
  virtual uint64_t changeCount() = 0;
  virtual bool read(ClipboardContent& out, size_t maxBytes, std::string& note) = 0;
  // Streaming-friendly read: may populate `out.filePaths` without loading files into RAM,
  // and respects per-type filters. Default delegates to `read`.
  virtual bool readFiltered(ClipboardContent& out, size_t maxBytes,
                            bool allowText, bool allowImage, bool allowFiles,
                            std::string& note) {
    if (!read(out, maxBytes, note)) return false;
    if (!allowText) out.text.clear();
    if (!allowImage) out.image.clear();
    if (!allowFiles) { out.files.clear(); out.filePaths.clear(); }
    return !out.empty();
  }
  virtual bool write(const ClipboardContent& in, std::string& note) = 0;
  // Directory where streaming decoder writes received files ("" = keep in-memory, for tests).
  virtual std::string receiveRoot() const { return defaultClipboardReceiveRoot(); }
  // Directory where cross-machine drag-and-drop writes received files ("" = keep in-memory).
  virtual std::string dragReceiveRoot() const { return defaultDragDropReceiveRoot(); }
  // Optional: true while user is actively dragging with the primary mouse button.
  virtual bool isDragInProgress() const { return false; }
  // Optional: query files currently being dragged with the mouse (for cross-machine Drag & Drop).
  virtual bool readDragFiles(std::vector<std::string>& paths) { (void)paths; return false; }
  virtual void pump(int timeoutMs) { std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs)); }
  // Wake / cancel any blocking OS call (e.g. main-queue dispatch) before joining clipThread_.
  virtual void cancelPending() {}
  virtual void threadShutdown() {}
};

// Factories implemented per platform (macOS / Windows / Linux) plus the null backend.
std::unique_ptr<IScreenInfo> createScreenInfo(Backend backend, int fallbackW, int fallbackH);
std::unique_ptr<IInputInjector> createInjector(Backend backend);
std::unique_ptr<IInputCapture> createCapture(Backend backend, Engine& engine);
std::unique_ptr<IClipboard> createClipboard(Backend backend);

// In-memory clipboard used by the null backend and tests.
class NullClipboard : public IClipboard {
 public:
  uint64_t changeCount() override { std::lock_guard<std::mutex> lk(mu_); return seq_; }
  bool read(ClipboardContent& out, size_t maxBytes, std::string& note) override {
    std::lock_guard<std::mutex> lk(mu_);
    if (content_.byteSize() > maxBytes) { note = "clipboard exceeds size limit"; return false; }
    out = content_;
    return !out.empty();
  }
  bool write(const ClipboardContent& in, std::string&) override {
    std::lock_guard<std::mutex> lk(mu_);
    content_ = in;
    ++seq_;
    ++remoteWrites_;
    return true;
  }
  std::string receiveRoot() const override { return ""; }  // decode into memory for test inspection
  std::string dragReceiveRoot() const override { return ""; }
  bool isDragInProgress() const override { std::lock_guard<std::mutex> lk(mu_); return dragInProgress_; }
  bool readDragFiles(std::vector<std::string>& paths) override {
    std::lock_guard<std::mutex> lk(mu_);
    if (dragPaths_.empty()) return false;
    paths = dragPaths_;
    return true;
  }
  void pump(int timeoutMs) override { std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeoutMs, 10))); }
  void setLocal(const ClipboardContent& c) { std::lock_guard<std::mutex> lk(mu_); content_ = c; ++seq_; }
  void setDragPaths(const std::vector<std::string>& p, bool active = true) {
    std::lock_guard<std::mutex> lk(mu_);
    dragPaths_ = p;
    dragInProgress_ = active && !p.empty();
  }
  void setDragInProgress(bool active) { std::lock_guard<std::mutex> lk(mu_); dragInProgress_ = active; }
  ClipboardContent content() const { std::lock_guard<std::mutex> lk(mu_); return content_; }
  int remoteWrites() const { std::lock_guard<std::mutex> lk(mu_); return remoteWrites_; }

 private:
  mutable std::mutex mu_;
  ClipboardContent content_;
  std::vector<std::string> dragPaths_;
  bool dragInProgress_ = false;
  uint64_t seq_ = 0;
  int remoteWrites_ = 0;
};

// Recording injector used by the null backend and tests.
class NullInjector : public IInputInjector {
 public:
  void moveTo(int x, int y) override {
    std::lock_guard<std::mutex> lk(mu_);
    moves_.push_back({x, y});
  }
  void button(int which, bool down) override {
    std::lock_guard<std::mutex> lk(mu_);
    buttons_.push_back({which, down});
    if (down) pressedButtons_.insert(which); else pressedButtons_.erase(which);
  }
  void wheel(int dx, int dy) override {
    std::lock_guard<std::mutex> lk(mu_);
    wheels_.push_back({dx, dy});
  }
  void wheelSmooth(int dx120, int dy120) override {
    std::lock_guard<std::mutex> lk(mu_);
    smoothWheels_.push_back({dx120, dy120});
  }
  void key(uint16_t hid, bool down) override {
    std::lock_guard<std::mutex> lk(mu_);
    keys_.push_back({hid, down});
    if (down) pressedKeys_.insert(hid); else pressedKeys_.erase(hid);
  }
  void keyUnicode(uint32_t cp, bool down) override {
    std::lock_guard<std::mutex> lk(mu_);
    unicodeKeys_.push_back({cp, down});
  }
  void releaseAll() override {
    std::lock_guard<std::mutex> lk(mu_);
    pressedKeys_.clear();
    pressedButtons_.clear();
    ++releaseAllCount_;
  }
  void warpLocal(int x, int y) override {
    std::lock_guard<std::mutex> lk(mu_);
    warps_.push_back({x, y});
  }
  void wakeDisplay() override {
    std::lock_guard<std::mutex> lk(mu_);
    ++wakeCount_;
  }
  void showSwitchCue(int x, int y) override {
    std::lock_guard<std::mutex> lk(mu_);
    ++switchCueCount_;
    lastCue_ = {x, y};
  }
  void notifyDroppedFiles(const std::vector<std::string>& paths, int x, int y) override {
    std::lock_guard<std::mutex> lk(mu_);
    droppedFiles_ = paths;
    lastDropPos_ = {x, y};
  }

  std::vector<std::pair<int, int>> moves() const { std::lock_guard<std::mutex> lk(mu_); return moves_; }
  std::vector<std::pair<int, int>> warps() const { std::lock_guard<std::mutex> lk(mu_); return warps_; }
  std::vector<std::pair<uint16_t, bool>> keys() const { std::lock_guard<std::mutex> lk(mu_); return keys_; }
  std::vector<std::pair<uint32_t, bool>> unicodeKeys() const { std::lock_guard<std::mutex> lk(mu_); return unicodeKeys_; }
  std::vector<std::pair<int, bool>> buttons() const { std::lock_guard<std::mutex> lk(mu_); return buttons_; }
  std::vector<std::pair<int, int>> wheels() const { std::lock_guard<std::mutex> lk(mu_); return wheels_; }
  std::vector<std::pair<int, int>> smoothWheels() const { std::lock_guard<std::mutex> lk(mu_); return smoothWheels_; }
  bool keyDown(uint16_t h) const { std::lock_guard<std::mutex> lk(mu_); return pressedKeys_.count(h) != 0; }
  bool buttonDown(int b) const { std::lock_guard<std::mutex> lk(mu_); return pressedButtons_.count(b) != 0; }
  int releaseAllCount() const { std::lock_guard<std::mutex> lk(mu_); return releaseAllCount_; }
  int wakeCount() const { std::lock_guard<std::mutex> lk(mu_); return wakeCount_; }
  int switchCueCount() const { std::lock_guard<std::mutex> lk(mu_); return switchCueCount_; }
  std::vector<std::string> droppedFiles() const { std::lock_guard<std::mutex> lk(mu_); return droppedFiles_; }
  void clearRecords() {
    std::lock_guard<std::mutex> lk(mu_);
    moves_.clear(); warps_.clear(); keys_.clear(); unicodeKeys_.clear();
    buttons_.clear(); wheels_.clear(); smoothWheels_.clear(); droppedFiles_.clear();
  }

 private:
  mutable std::mutex mu_;
  std::vector<std::pair<int, int>> moves_, warps_, wheels_, smoothWheels_;
  std::vector<std::pair<uint16_t, bool>> keys_;
  std::vector<std::pair<uint32_t, bool>> unicodeKeys_;
  std::vector<std::pair<int, bool>> buttons_;
  std::set<uint16_t> pressedKeys_;
  std::set<int> pressedButtons_;
  std::vector<std::string> droppedFiles_;
  std::pair<int, int> lastCue_{0, 0}, lastDropPos_{0, 0};
  int releaseAllCount_ = 0;
  int wakeCount_ = 0;
  int switchCueCount_ = 0;
};

class NullScreenInfo : public IScreenInfo {
 public:
  NullScreenInfo(int w, int h) : w_(w), h_(h) {}
  int width() const override { return w_; }
  int height() const override { return h_; }
  bool cursorPos(int& x, int& y) const override { x = w_ / 2; y = h_ / 2; return true; }
 private:
  int w_, h_;
};

class NullCapture : public IInputCapture {
 public:
  bool start() override { return true; }
  void stop() override {}
};

}  // namespace osyn
