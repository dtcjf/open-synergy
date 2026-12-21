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
  virtual bool cursorPos(int& x, int& y) const = 0;  // host screen coords, top-left origin
};

struct IInputInjector {
  virtual ~IInputInjector() = default;
  virtual void moveTo(int x, int y) = 0;                 // absolute, this screen's pixel coords
  virtual void button(int which, bool down) = 0;         // 1=left 2=right 3=middle
  virtual void wheel(int dx, int dy) = 0;                // notches
  virtual void key(uint16_t hid, bool down) = 0;
  virtual void releaseAll() = 0;
  virtual void warpLocal(int x, int y) { moveTo(x, y); }  // server-side parking/return warp
  // Server-side remote capture transitions (e.g. macOS disassociates cursor while remote).
  virtual void beginRemoteCapture(int parkX, int parkY) { warpLocal(parkX, parkY); }
  virtual void endRemoteCapture(int returnX, int returnY) { warpLocal(returnX, returnY); }
  // Verify OS permissions for injection (e.g. macOS Accessibility for client).
  virtual bool checkPermission(std::string& reason) const { (void)reason; return true; }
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
  // Cheap counter that changes whenever the clipboard content changes.
  virtual uint64_t changeCount() = 0;
  // Snapshot supported content (text / image / files). `note` receives a
  // human-readable reason when something was skipped (e.g. over maxBytes).
  virtual bool read(ClipboardContent& out, size_t maxBytes, std::string& note) = 0;
  // Replace the clipboard with `in` (files are written to a local folder first).
  virtual bool write(const ClipboardContent& in, std::string& note) = 0;
  // Wait up to timeoutMs, servicing platform messages (Windows clipboard owner).
  virtual void pump(int timeoutMs) { std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs)); }
  // Release thread-affine resources; called on the worker thread before it exits.
  virtual void threadShutdown() {}
};

// Factories implemented per platform (macOS / Windows) plus the null backend.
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
  void pump(int timeoutMs) override { std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeoutMs, 10))); }
  // Simulate the user copying something on this machine.
  void setLocal(const ClipboardContent& c) { std::lock_guard<std::mutex> lk(mu_); content_ = c; ++seq_; }
  ClipboardContent content() const { std::lock_guard<std::mutex> lk(mu_); return content_; }
  int remoteWrites() const { std::lock_guard<std::mutex> lk(mu_); return remoteWrites_; }
 private:
  mutable std::mutex mu_;
  ClipboardContent content_;
  uint64_t seq_ = 0;
  int remoteWrites_ = 0;
};

// Recording injector used by the null backend and tests.
class NullInjector : public IInputInjector {
 public:
  void moveTo(int x, int y) override { moves_.push_back({x, y}); }
  void button(int which, bool down) override {
    buttons_.push_back({which, down});
    if (down) pressedButtons_.insert(which); else pressedButtons_.erase(which);
  }
  void wheel(int dx, int dy) override { wheels_.push_back({dx, dy}); }
  void key(uint16_t hid, bool down) override {
    keys_.push_back({hid, down});
    if (down) pressedKeys_.insert(hid); else pressedKeys_.erase(hid);
  }
  void releaseAll() override { pressedKeys_.clear(); pressedButtons_.clear(); ++releaseAllCount_; }
  void warpLocal(int x, int y) override { warps_.push_back({x, y}); }

  const std::vector<std::pair<int,int>>& moves() const { return moves_; }
  const std::vector<std::pair<int,int>>& warps() const { return warps_; }
  const std::vector<std::pair<uint16_t,bool>>& keys() const { return keys_; }
  const std::vector<std::pair<int,bool>>& buttons() const { return buttons_; }
  const std::vector<std::pair<int,int>>& wheels() const { return wheels_; }
  bool keyDown(uint16_t h) const { return pressedKeys_.count(h) != 0; }
  bool buttonDown(int b) const { return pressedButtons_.count(b) != 0; }
  int releaseAllCount() const { return releaseAllCount_; }
  void clearRecords() { moves_.clear(); warps_.clear(); keys_.clear(); buttons_.clear(); wheels_.clear(); }
 private:
  std::vector<std::pair<int,int>> moves_, warps_, wheels_;
  std::vector<std::pair<uint16_t,bool>> keys_;
  std::vector<std::pair<int,bool>> buttons_;
  std::set<uint16_t> pressedKeys_;
  std::set<int> pressedButtons_;
  int releaseAllCount_ = 0;
};

class NullScreenInfo : public IScreenInfo {
 public:
  NullScreenInfo(int w, int h) : w_(w), h_(h) {}
  int width() const override { return w_; }
  int height() const override { return h_; }
  bool cursorPos(int& x, int& y) const override { x = w_ / 2; y = h_ / 2; return true; }
 private: int w_, h_;
};

class NullCapture : public IInputCapture {
 public:
  bool start() override { return true; }
  void stop() override {}
};

}  // namespace osyn
