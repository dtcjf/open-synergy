// macOS clipboard backend (NSPasteboard): plain text, images (PNG/TIFF),
// zero-RAM streaming Finder file copies, and Drag pasteboard inspection.
#import <Cocoa/Cocoa.h>
#include "Clipboard.h"
#include "Logger.h"
#include "PlatformReal.h"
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

struct MacClipboard : IClipboard {
  NSInteger lastDragChangeCount = -1;

  uint64_t changeCount() override {
    @autoreleasepool {
      return uint64_t([[NSPasteboard generalPasteboard] changeCount]);
    }
  }

  bool readFiltered(ClipboardContent& out, size_t maxBytes,
                    bool allowText, bool allowImage, bool allowFiles,
                    std::string& note) override {
    @autoreleasepool {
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
          if (!out.filePaths.empty()) return true;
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
      return !out.empty();
    }
  }

  bool read(ClipboardContent& out, size_t maxBytes, std::string& note) override {
    return readFiltered(out, maxBytes, true, true, true, note);
  }

  bool readDragFiles(std::vector<std::string>& paths) override {
    paths.clear();
    @autoreleasepool {
      NSPasteboard* dpb = [NSPasteboard pasteboardWithName:NSPasteboardNameDrag];
      if (!dpb) return false;
      NSInteger cc = [dpb changeCount];
      if (cc == lastDragChangeCount) return false;
      NSArray* urls = [dpb readObjectsForClasses:@[ [NSURL class] ]
                                         options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
      if (urls.count == 0) return false;
      lastDragChangeCount = cc;
      for (NSURL* u in urls) {
        NSURL* fp = [u filePathURL] ?: u;
        const char* p = [[fp path] UTF8String];
        if (p && *p) paths.emplace_back(p);
      }
      return !paths.empty();
    }
  }

  bool write(const ClipboardContent& in, std::string& note) override {
    @autoreleasepool {
      NSPasteboard* pb = [NSPasteboard generalPasteboard];

      // Already streamed to disk by ClipStreamDecoder:
      if (!in.filePaths.empty()) {
        NSMutableArray* items = [NSMutableArray arrayWithCapacity:in.filePaths.size()];
        for (auto& p : in.filePaths) [items addObject:[NSURL fileURLWithPath:toNS(p)]];
        [pb clearContents];
        return [pb writeObjects:items];
      }

      if (!in.files.empty()) {
        std::vector<std::string> top;
        std::string err;
        bool ok = materializeClipboardFiles(in.files, defaultClipboardReceiveRoot(), top, err);
        if (!err.empty()) note = err;
        if (ok) {
          NSMutableArray* items = [NSMutableArray arrayWithCapacity:top.size()];
          for (auto& p : top) [items addObject:[NSURL fileURLWithPath:toNS(p)]];
          [pb clearContents];
          return [pb writeObjects:items];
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
      if (types.count == 0) return false;

      [pb clearContents];
      [pb declareTypes:types owner:nil];
      bool ok = true;
      if (!in.text.empty()) ok &= [pb setString:toNS(normalizeNewlinesLF(in.text)) forType:NSPasteboardTypeString] == YES;
      if (pngData) ok &= [pb setData:pngData forType:NSPasteboardTypePNG] == YES;
      if (tiffData) ok &= [pb setData:tiffData forType:NSPasteboardTypeTIFF] == YES;
      return ok;
    }
  }
};

}  // namespace

std::unique_ptr<IClipboard> createRealClipboard() { return std::make_unique<MacClipboard>(); }

}  // namespace osyn
