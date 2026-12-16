#include "KeyMap.h"

namespace osyn {
namespace {
struct Row { uint16_t hid; int macVk; int winVk; int scan; bool ext; };
// macVk/winVk/scan = -1 when the platform has no direct equivalent.
const Row kRows[] = {
  {hid::kA,0,0x41,0x1E,false},{hid::kB,11,0x42,0x30,false},{hid::kC,8,0x43,0x2E,false},
  {hid::kD,2,0x44,0x20,false},{hid::kE,14,0x45,0x12,false},{hid::kF,3,0x46,0x21,false},
  {hid::kG,5,0x47,0x22,false},{hid::kH,4,0x48,0x23,false},{hid::kI,34,0x49,0x17,false},
  {hid::kJ,38,0x4A,0x24,false},{hid::kK,40,0x4B,0x25,false},{hid::kL,37,0x4C,0x26,false},
  {hid::kM,46,0x4D,0x32,false},{hid::kN,45,0x4E,0x31,false},{hid::kO,31,0x4F,0x18,false},
  {hid::kP,35,0x50,0x19,false},{hid::kQ,12,0x51,0x10,false},{hid::kR,15,0x52,0x13,false},
  {hid::kS,1,0x53,0x1F,false},{hid::kT,17,0x54,0x14,false},{hid::kU,32,0x55,0x16,false},
  {hid::kV,9,0x56,0x2F,false},{hid::kW,13,0x57,0x11,false},{hid::kX,7,0x58,0x2D,false},
  {hid::kY,16,0x59,0x15,false},{hid::kZ,6,0x5A,0x2C,false},
  {hid::k1,18,0x31,0x02,false},{hid::k2,19,0x32,0x03,false},{hid::k3,20,0x33,0x04,false},
  {hid::k4,21,0x34,0x05,false},{hid::k5,23,0x35,0x06,false},{hid::k6,22,0x36,0x07,false},
  {hid::k7,26,0x37,0x08,false},{hid::k8,28,0x38,0x09,false},{hid::k9,25,0x39,0x0A,false},
  {hid::k0,29,0x30,0x0B,false},
  {hid::kEnter,36,0x0D,0x1C,false},{hid::kEscape,53,0x1B,0x01,false},
  {hid::kBackspace,51,0x08,0x0E,false},{hid::kTab,48,0x09,0x0F,false},
  {hid::kSpace,49,0x20,0x39,false},{hid::kMinus,27,0xBD,0x0C,false},
  {hid::kEqual,24,0xBB,0x0D,false},{hid::kLeftBracket,33,0xDB,0x1A,false},
  {hid::kRightBracket,30,0xDD,0x1B,false},{hid::kBackslash,42,0xDC,0x2B,false},
  {hid::kSemicolon,41,0xBA,0x27,false},{hid::kQuote,39,0xDE,0x28,false},
  {hid::kGrave,50,0xC0,0x29,false},{hid::kComma,43,0xBC,0x33,false},
  {hid::kPeriod,47,0xBE,0x34,false},{hid::kSlash,44,0xBF,0x35,false},
  {hid::kCapsLock,57,0x14,0x3A,false},
  {hid::kF1,122,0x70,0x3B,false},{hid::kF2,120,0x71,0x3C,false},{hid::kF3,99,0x72,0x3D,false},
  {hid::kF4,118,0x73,0x3E,false},{hid::kF5,96,0x74,0x3F,false},{hid::kF6,97,0x75,0x40,false},
  {hid::kF7,98,0x76,0x41,false},{hid::kF8,100,0x77,0x42,false},{hid::kF9,101,0x78,0x43,false},
  {hid::kF10,109,0x79,0x44,false},{hid::kF11,103,0x7A,0x57,false},{hid::kF12,111,0x7B,0x58,false},
  {hid::kPrintScreen,-1,0x2C,0x37,true},{hid::kScrollLock,-1,0x91,0x46,false},
  {hid::kPause,-1,0x13,-1,false},{hid::kInsert,-1,0x2D,0x52,true},
  {hid::kHome,115,0x24,0x47,true},{hid::kPageUp,116,0x21,0x49,true},
  {hid::kDelete,117,0x2E,0x53,true},{hid::kEnd,119,0x23,0x4F,true},
  {hid::kPageDown,121,0x22,0x51,true},
  {hid::kRight,124,0x27,0x4D,true},{hid::kLeft,123,0x25,0x4B,true},
  {hid::kDown,125,0x28,0x50,true},{hid::kUp,126,0x26,0x48,true},
  {hid::kNumLock,71,0x90,0x45,false},{hid::kKpDivide,75,0x6F,0x35,true},
  {hid::kKpMultiply,67,0x6A,0x37,false},{hid::kKpMinus,78,0x6D,0x4A,false},
  {hid::kKpPlus,69,0x6B,0x4E,false},{hid::kKpEnter,76,-1,0x1C,true},
  {hid::kKp1,83,0x61,0x4F,false},{hid::kKp2,84,0x62,0x50,false},
  {hid::kKp3,85,0x63,0x51,false},{hid::kKp4,86,0x64,0x4B,false},
  {hid::kKp5,87,0x65,0x4C,false},{hid::kKp6,88,0x66,0x4D,false},
  {hid::kKp7,89,0x67,0x47,false},{hid::kKp8,91,0x68,0x48,false},
  {hid::kKp9,92,0x69,0x49,false},{hid::kKp0,82,0x60,0x52,false},
  {hid::kKpDot,65,0x6E,0x53,false},
  {hid::kLCtrl,59,0xA2,0x1D,false},{hid::kLShift,56,0xA0,0x2A,false},
  {hid::kLAlt,58,0xA4,0x38,false},{hid::kLGui,55,0x5B,0x5B,true},
  {hid::kRCtrl,62,0xA3,0x1D,true},{hid::kRShift,60,0xA1,0x36,false},
  {hid::kRAlt,61,0xA5,0x38,true},{hid::kRGui,54,0x5C,0x5C,true},
};
}  // namespace

uint16_t modifierBit(uint16_t h) {
  if (h >= hid::kLCtrl && h <= hid::kRGui) return uint16_t(1u << (h - hid::kLCtrl));
  return 0;
}
uint16_t hidFromMacVk(int vk) { for (auto& r : kRows) if (r.macVk == vk) return r.hid; return hid::kNone; }
int macVkFromHid(uint16_t h) { for (auto& r : kRows) if (r.hid == h) return r.macVk; return -1; }
uint16_t hidFromWinVk(int vk) {
  for (auto& r : kRows) if (r.winVk == vk) return r.hid;
  // Generic fallback modifier VKs (some virtual/RDP keyboards emit these)
  if (vk == 0x10) return hid::kLShift;
  if (vk == 0x11) return hid::kLCtrl;
  if (vk == 0x12) return hid::kLAlt;
  return hid::kNone;
}
int winVkFromHid(uint16_t h) { for (auto& r : kRows) if (r.hid == h) return r.winVk; return 0; }
int winScanFromHid(uint16_t h, bool& ext) {
  for (auto& r : kRows) if (r.hid == h) { ext = r.ext; return r.scan; }
  ext = false; return -1;
}

}  // namespace osyn
