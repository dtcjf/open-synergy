// macOS clipboard backend (NSPasteboard): plain text, images (PNG/TIFF),
// zero-RAM streaming Finder file copies, and Drag pasteboard inspection.
#import <ApplicationServices/ApplicationServices.h>
#import <Cocoa/Cocoa.h>
#include "Clipboard.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace osyn {
namespace {

NSString* toNS(const std::string& s) {
  NSString* r = [[[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding] autorelease];
  return r ? r : @"";
}

bool looksLikePng(const std::vector<uint8_t>& b) {
  return b.size() > 8 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G';
}

struct MainQueueTask {
  std::mutex mu;
  std::condition_variable cv;
  bool done = false;
  bool abandoned = false;
  std::function<void()> fn;
};

struct MacClipboard : IClipboard {
  NSInteger lastDragChangeCount = -1;
  std::atomic<bool> cancelled_{false};
  std::mutex taskMu_;
  std::shared_ptr<MainQueueTask> activeTask_;

  MacClipboard() {
    // Initialize drag baseline so any pre-existing Finder drag before startup is never transmitted.
    runOnMainSafe([this]() {
      NSPasteboard* dpb = [NSPasteboard pasteboardWithName:NSPasteboardNameDrag];
      if (dpb) lastDragChangeCount = [dpb changeCount];
    });
  }

  void cancelPending() override {
    cancelled_.store(true, std::memory_order_release);
    std::shared_ptr<MainQueueTask> t;
    {
      std::lock_guard<std::mutex> lk(taskMu_);
      t = activeTask_;
    }
    if (t) {
      std::lock_guard<std::mutex> lk(t->mu);
      t->abandoned = true;
      t->cv.notify_all();
    }
  }

  // Safely marshal AppKit NSPasteboard/NSBitmapImageRep calls onto the main queue when NSApp
  // is running, without deadlocking if the main thread calls Engine::stop() -> clipThread_.join().
  bool runOnMainSafe(std::function<void()> fn) {
    if (cancelled_.load(std::memory_order_acquire)) return false;
    if ([NSThread isMainThread] || NSApp == nil) {
      @autoreleasepool {
        fn();
      }
      return true;
    }

    auto task = std::make_shared<MainQueueTask>();
    task->fn = std::move(fn);
    {
      std::lock_guard<std::mutex> lk(taskMu_);
      if (cancelled_.load(std::memory_order_acquire)) return false;
      activeTask_ = task;
    }

    dispatch_async(dispatch_get_main_queue(), ^{
      std::lock_guard<std::mutex> lk(task->mu);
      if (!task->abandoned) {
        @autoreleasepool {
          task->fn();
        }
      }
      task->done = true;
      task->cv.notify_all();
    });

    bool completed = false;
    {
      std::unique_lock<std::mutex> lk(task->mu);
      task->cv.wait_for(lk, std::chrono::milliseconds(1500), [&] {
        return task->done || task->abandoned || cancelled_.load(std::memory_order_acquire);
      });
      if (!task->done) {
        task->abandoned = true;
      } else if (!task->abandoned) {
        completed = true;
      }
    }
    {
      std::lock_guard<std::mutex> lk(taskMu_);
      if (activeTask_ == task) activeTask_.reset();
    }
    return completed;
  }

  bool isDragInProgress() const override {
    return CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState, kCGMouseButtonLeft);
  }

  uint64_t changeCount() override {
    uint64_t cc = 0;
    bool dragging = isDragInProgress();
    runOnMainSafe([&]() {
      cc = uint64_t([[NSPasteboard generalPasteboard] changeCount]);
      // While no drag button is held, advance lastDragChangeCount past local Finder drags so
      // a subsequent non-file drag across an edge never re-transmits an old local drag.
      if (!dragging) {
        NSPasteboard* dpb = [NSPasteboard pasteboardWithName:NSPasteboardNameDrag];
        if (dpb) lastDragChangeCount = [dpb changeCount];
      }
    });
    return cc;
  }

  bool readFiltered(ClipboardContent& out, size_t maxBytes,
                    bool allowText, bool allowImage, bool allowFiles,
                    std::string& note) override {
    bool ok = false;
    runOnMainSafe([&]() {
      NSPasteboard* pb = [NSPasteboard generalPasteboard];

      // 1) Files copied in Finder: return lightweight file paths for streaming (zero full-file RAM!).
      if (allowFiles) {
        NSArray* urls = [pb readObjectsForClasses:@[ [NSURL class] ]
                                          options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
        if (urls.count > 0) {
          for (NSURL* u in urls) {
            NSURL* fp = [u filePathURL] ?: u;
            const char* p = [[fp path] UTF8String];
            if (p && *p) out.filePaths.emplace_back(p);
          }
          if (!out.filePaths.empty()) {
            ok = true;
            return;
          }
        }
      }

      // 2) Plain text.
      if (allowText) {
        NSString* s = [pb stringForType:NSPasteboardTypeString];
        if (s) {
          const char* u = [s UTF8String];
          if (u) out.text = normalizeNewlinesLF(u);
          if (out.text.size() > maxBytes) {
            note = "copied text exceeds the clipboard size limit, not synced";
            out.text.clear();
          }
        }
      }

      // 3) Image (preserved alongside text when both exist, e.g. rich app copies).
      if (allowImage) {
        NSData* png = [pb dataForType:NSPasteboardTypePNG];
        if (!png) {
          NSData* tiff = [pb dataForType:NSPasteboardTypeTIFF];
          if (tiff) {
            NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:tiff];
            if (rep) png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
          }
        }
        if (png.length > maxBytes) {
          if (out.text.empty()) note = "copied image exceeds the clipboard size limit, not synced";
        } else if (png.length > 0 && out.text.size() + png.length <= maxBytes) {
          const uint8_t* b = static_cast<const uint8_t*>(png.bytes);
          out.image.assign(b, b + png.length);
        }
      }
      ok = !out.empty();
    });
    return ok;
  }

  bool read(ClipboardContent& out, size_t maxBytes, std::string& note) override {
    return readFiltered(out, maxBytes, true, true, true, note);
  }

  bool readDragFiles(std::vector<std::string>& paths) override {
    paths.clear();
    bool ok = false;
    runOnMainSafe([&]() {
      NSPasteboard* dpb = [NSPasteboard pasteboardWithName:NSPasteboardNameDrag];
      if (!dpb) return;
      NSInteger cc = [dpb changeCount];
      if (cc == lastDragChangeCount) return;
      NSArray* urls = [dpb readObjectsForClasses:@[ [NSURL class] ]
                                         options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
      if (urls.count == 0) return;
      lastDragChangeCount = cc;
      for (NSURL* u in urls) {
        NSURL* fp = [u filePathURL] ?: u;
        const char* p = [[fp path] UTF8String];
        if (p && *p) paths.emplace_back(p);
      }
      ok = !paths.empty();
    });
    return ok;
  }

  bool write(const ClipboardContent& in, std::string& note) override {
    bool ok = false;
    runOnMainSafe([&]() {
      NSPasteboard* pb = [NSPasteboard generalPasteboard];

      // Already streamed to disk by ClipStreamDecoder:
      if (!in.filePaths.empty()) {
        NSMutableArray* items = [NSMutableArray arrayWithCapacity:in.filePaths.size()];
        for (auto& p : in.filePaths) [items addObject:[NSURL fileURLWithPath:toNS(p)]];
        [pb clearContents];
        ok = [pb writeObjects:items] == YES;
        return;
      }

      if (!in.files.empty()) {
        std::vector<std::string> top;
        std::string err;
        bool matOk = materializeClipboardFiles(in.files, receiveRoot(), top, err);
        if (!err.empty()) note = err;
        if (matOk) {
          NSMutableArray* items = [NSMutableArray arrayWithCapacity:top.size()];
          for (auto& p : top) [items addObject:[NSURL fileURLWithPath:toNS(p)]];
          [pb clearContents];
          ok = [pb writeObjects:items] == YES;
          return;
        }
      }

      NSData* pngData = nil;
      NSData* tiffData = nil;
      if (!in.image.empty()) {
        NSData* raw = [NSData dataWithBytes:in.image.data() length:in.image.size()];
        NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:raw];
        if (rep) {
          pngData = looksLikePng(in.image) ? raw : [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
          tiffData = [rep TIFFRepresentation];
        } else {
          note = "received image could not be decoded";
        }
      }

      NSMutableArray* types = [NSMutableArray array];
      if (!in.text.empty()) [types addObject:NSPasteboardTypeString];
      if (pngData) [types addObject:NSPasteboardTypePNG];
      if (tiffData) [types addObject:NSPasteboardTypeTIFF];
      if (types.count == 0) return;

      [pb clearContents];
      [pb declareTypes:types owner:nil];
      bool wrote = true;
      if (!in.text.empty()) wrote &= [pb setString:toNS(normalizeNewlinesLF(in.text)) forType:NSPasteboardTypeString] == YES;
      if (pngData) wrote &= [pb setData:pngData forType:NSPasteboardTypePNG] == YES;
      if (tiffData) wrote &= [pb setData:tiffData forType:NSPasteboardTypeTIFF] == YES;
      ok = wrote;
    });
    return ok;
  }
};

}  // namespace

std::unique_ptr<IClipboard> createRealClipboard() { return std::make_unique<MacClipboard>(); }

}  // namespace osyn
