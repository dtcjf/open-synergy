#include "KeyMap.h"

namespace osyn {
namespace {
struct Row { uint16_t hid; int macVk; int winVk; int scan; bool ext; uint32_t x11Sym; };
// macVk/winVk/scan = -1 when the platform has no direct equivalent.
const Row kRows[] = {
  {hid::kA,0,0x41,0x1E,false,0x0061},{hid::kB,11,0x42,0x30,false,0x0062},{hid::kC,8,0x43,0x2E,false,0x0063},
  {hid::kD,2,0x44,0x20,false,0x0064},{hid::kE,14,0x45,0x12,false,0x0065},{hid::kF,3,0x46,0x21,false,0x0066},
  {hid::kG,5,0x47,0x22,false,0x0067},{hid::kH,4,0x48,0x23,false,0x0068},{hid::kI,34,0x49,0x17,false,0x0069},
  {hid::kJ,38,0x4A,0x24,false,0x006A},{hid::kK,40,0x4B,0x25,false,0x006B},{hid::kL,37,0x4C,0x26,false,0x006C},
  {hid::kM,46,0x4D,0x32,false,0x006D},{hid::kN,45,0x4E,0x31,false,0x006E},{hid::kO,31,0x4F,0x18,false,0x006F},
  {hid::kP,35,0x50,0x19,false,0x0070},{hid::kQ,12,0x51,0x10,false,0x0071},{hid::kR,15,0x52,0x13,false,0x0072},
  {hid::kS,1,0x53,0x1F,false,0x0073},{hid::kT,17,0x54,0x14,false,0x0074},{hid::kU,32,0x55,0x16,false,0x0075},
  {hid::kV,9,0x56,0x2F,false,0x0076},{hid::kW,13,0x57,0x11,false,0x0077},{hid::kX,7,0x58,0x2D,false,0x0078},
  {hid::kY,16,0x59,0x15,false,0x0079},{hid::kZ,6,0x5A,0x2C,false,0x007A},
  {hid::k1,18,0x31,0x02,false,0x0031},{hid::k2,19,0x32,0x03,false,0x0032},{hid::k3,20,0x33,0x04,false,0x0033},
  {hid::k4,21,0x34,0x05,false,0x0034},{hid::k5,23,0x35,0x06,false,0x0035},{hid::k6,22,0x36,0x07,false,0x0036},
  {hid::k7,26,0x37,0x08,false,0x0037},{hid::k8,28,0x38,0x09,false,0x0038},{hid::k9,25,0x39,0x0A,false,0x0039},
  {hid::k0,29,0x30,0x0B,false,0x0030},
  {hid::kEnter,36,0x0D,0x1C,false,0xFF0D},{hid::kEscape,53,0x1B,0x01,false,0xFF1B},
  {hid::kBackspace,51,0x08,0x0E,false,0xFF08},{hid::kTab,48,0x09,0x0F,false,0xFF09},
  {hid::kSpace,49,0x20,0x39,false,0x0020},{hid::kMinus,27,0xBD,0x0C,false,0x002D},
  {hid::kEqual,24,0xBB,0x0D,false,0x003D},{hid::kLeftBracket,33,0xDB,0x1A,false,0x005B},
  {hid::kRightBracket,30,0xDD,0x1B,false,0x005D},{hid::kBackslash,42,0xDC,0x2B,false,0x005C},
  {hid::kSemicolon,41,0xBA,0x27,false,0x003B},{hid::kQuote,39,0xDE,0x28,false,0x0027},
  {hid::kGrave,50,0xC0,0x29,false,0x0060},{hid::kComma,43,0xBC,0x33,false,0x002C},
  {hid::kPeriod,47,0xBE,0x34,false,0x002E},{hid::kSlash,44,0xBF,0x35,false,0x002F},
  {hid::kCapsLock,57,0x14,0x3A,false,0xFFE5},
  {hid::kF1,122,0x70,0x3B,false,0xFFBE},{hid::kF2,120,0x71,0x3C,false,0xFFBF},{hid::kF3,99,0x72,0x3D,false,0xFFC0},
  {hid::kF4,118,0x73,0x3E,false,0xFFC1},{hid::kF5,96,0x74,0x3F,false,0xFFC2},{hid::kF6,97,0x75,0x40,false,0xFFC3},
  {hid::kF7,98,0x76,0x41,false,0xFFC4},{hid::kF8,100,0x77,0x42,false,0xFFC5},{hid::kF9,101,0x78,0x43,false,0xFFC6},
  {hid::kF10,109,0x79,0x44,false,0xFFC7},{hid::kF11,103,0x7A,0x57,false,0xFFC8},{hid::kF12,111,0x7B,0x58,false,0xFFC9},
  {hid::kPrintScreen,-1,0x2C,0x37,true,0xFF61},{hid::kScrollLock,-1,0x91,0x46,false,0xFF14},
  {hid::kPause,-1,0x13,-1,false,0xFF13},{hid::kInsert,-1,0x2D,0x52,true,0xFF63},
  {hid::kHome,115,0x24,0x47,true,0xFF50},{hid::kPageUp,116,0x21,0x49,true,0xFF55},
  {hid::kDelete,117,0x2E,0x53,true,0xFFFF},{hid::kEnd,119,0x23,0x4F,true,0xFF57},
  {hid::kPageDown,121,0x22,0x51,true,0xFF56},
  {hid::kRight,124,0x27,0x4D,true,0xFF53},{hid::kLeft,123,0x25,0x4B,true,0xFF51},
  {hid::kDown,125,0x28,0x50,true,0xFF54},{hid::kUp,126,0x26,0x48,true,0xFF52},
  {hid::kNumLock,71,0x90,0x45,true,0xFF7F},{hid::kKpDivide,75,0x6F,0x35,true,0xFFAF},
  {hid::kKpMultiply,67,0x6A,0x37,false,0xFFAA},{hid::kKpMinus,78,0x6D,0x4A,false,0xFFAD},
  {hid::kKpPlus,69,0x6B,0x4E,false,0xFFAB},{hid::kKpEnter,76,-1,0x1C,true,0xFF8D},
  {hid::kKp1,83,0x61,0x4F,false,0xFFB1},{hid::kKp2,84,0x62,0x50,false,0xFFB2},
  {hid::kKp3,85,0x63,0x51,false,0xFFB3},{hid::kKp4,86,0x64,0x4B,false,0xFFB4},
  {hid::kKp5,87,0x65,0x4C,false,0xFFB5},{hid::kKp6,88,0x66,0x4D,false,0xFFB6},
  {hid::kKp7,89,0x67,0x47,false,0xFFB7},{hid::kKp8,91,0x68,0x48,false,0xFFB8},
  {hid::kKp9,92,0x69,0x49,false,0xFFB9},{hid::kKp0,82,0x60,0x52,false,0xFFB0},
  {hid::kKpDot,65,0x6E,0x53,false,0xFFAE},
  // ISO, ContextMenu, F13-F24
  {hid::kNonUSBackslash,10,0xE2,0x56,false,0x003C},
  {hid::kMenu,110,0x5D,0x5D,true,0xFF67},
  {hid::kF13,105,0x7C,0x64,false,0xFFCA},{hid::kF14,107,0x7D,0x65,false,0xFFCB},
  {hid::kF15,113,0x7E,0x66,false,0xFFCC},{hid::kF16,106,0x7F,0x67,false,0xFFCD},
  {hid::kF17,64,0x80,0x68,false,0xFFCE},{hid::kF18,79,0x81,0x69,false,0xFFCF},
  {hid::kF19,80,0x82,0x6A,false,0xFFD0},{hid::kF20,90,0x83,0x6B,false,0xFFD1},
  {hid::kF21,-1,0x84,0x6C,false,0xFFD2},{hid::kF22,-1,0x85,0x6D,false,0xFFD3},
  {hid::kF23,-1,0x86,0x6E,false,0xFFD4},{hid::kF24,-1,0x87,0x6F,false,0xFFD5},
  // Modifiers
  {hid::kLCtrl,59,0xA2,0x1D,false,0xFFE3},{hid::kLShift,56,0xA0,0x2A,false,0xFFE1},
  {hid::kLAlt,58,0xA4,0x38,false,0xFFE9},{hid::kLGui,55,0x5B,0x5B,true,0xFFEB},
  {hid::kRCtrl,62,0xA3,0x1D,true,0xFFE4},{hid::kRShift,60,0xA1,0x36,false,0xFFE2},
  {hid::kRAlt,61,0xA5,0x38,true,0xFFEA},{hid::kRGui,54,0x5C,0x5C,true,0xFFEC},
  // Consumer / Media keys (VK-only on Windows, NX_KEYTYPE on macOS, XF86 on X11)
  {hid::kMediaMute,-1,0xAD,-1,false,0x1008FF12},
  {hid::kMediaVolDown,-1,0xAE,-1,false,0x1008FF11},
  {hid::kMediaVolUp,-1,0xAF,-1,false,0x1008FF13},
  {hid::kMediaNext,-1,0xB0,-1,false,0x1008FF17},
  {hid::kMediaPrev,-1,0xB1,-1,false,0x1008FF16},
  {hid::kMediaStop,-1,0xB2,-1,false,0x1008FF15},
  {hid::kMediaPlayPause,-1,0xB3,-1,false,0x1008FF14},
};
}  // namespace

uint16_t modifierBit(uint16_t h) {
  if (h >= hid::kLCtrl && h <= hid::kRGui) return uint16_t(1u << (h - hid::kLCtrl));
  return 0;
}

uint16_t swapCmdCtrlHid(uint16_t h) {
  switch (h) {
    case hid::kLCtrl: return hid::kLGui;
    case hid::kLGui:  return hid::kLCtrl;
    case hid::kRCtrl: return hid::kRGui;
    case hid::kRGui:  return hid::kRCtrl;
    default: return h;
  }
}

uint16_t hidFromMacVk(int vk) {
  if (vk < 0) return hid::kNone;
  for (auto& r : kRows) if (r.macVk == vk) return r.hid;
  return hid::kNone;
}
int macVkFromHid(uint16_t h) { for (auto& r : kRows) if (r.hid == h) return r.macVk; return -1; }

// macOS NX_KEYTYPE_* constants from <IOKit/hidsystem/ev_keymap.h>:
// SOUND_UP=0, SOUND_DOWN=1, MUTE=7, PLAY=16, NEXT=17, PREVIOUS=18, FAST=19, REWIND=20
uint16_t hidFromMacMediaKey(int nxKeyType) {
  switch (nxKeyType) {
    case 0:  return hid::kMediaVolUp;
    case 1:  return hid::kMediaVolDown;
    case 7:  return hid::kMediaMute;
    case 16: return hid::kMediaPlayPause;
    case 17:
    case 19: return hid::kMediaNext;
    case 18:
    case 20: return hid::kMediaPrev;
    default: return hid::kNone;
  }
}

int macMediaKeyFromHid(uint16_t h) {
  switch (h) {
    case hid::kMediaVolUp:     return 0;
    case hid::kMediaVolDown:   return 1;
    case hid::kMediaMute:      return 7;
    case hid::kMediaPlayPause: return 16;
    case hid::kMediaNext:      return 17;
    case hid::kMediaPrev:      return 18;
    default: return -1;
  }
}

uint16_t hidFromWinVk(int vk) {
  if (vk <= 0) return hid::kNone;
  for (auto& r : kRows) if (r.winVk == vk) return r.hid;
  if (vk == 0x10) return hid::kLShift;
  if (vk == 0x11) return hid::kLCtrl;
  if (vk == 0x12) return hid::kLAlt;
  if (vk == 0x0C) return hid::kKp5;  // VK_CLEAR (Numpad 5 with NumLock off)
  return hid::kNone;
}
int winVkFromHid(uint16_t h) {
  for (auto& r : kRows) if (r.hid == h) return r.winVk > 0 ? r.winVk : 0;
  return 0;
}
int winScanFromHid(uint16_t h, bool& ext) {
  for (auto& r : kRows) if (r.hid == h) { ext = r.ext; return r.scan; }
  ext = false; return -1;
}

uint16_t hidFromX11KeySym(uint32_t sym) {
  if (sym == 0) return hid::kNone;
  // Normalize uppercase ASCII letters A..Z to lowercase a..z
  if (sym >= 0x0041 && sym <= 0x005A) sym += 0x20;
  for (auto& r : kRows) if (r.x11Sym == sym) return r.hid;
  // X11 shift-level 0 numpad keysyms (returned by XLookupKeysym(&ev, 0)) & AltGr
  switch (sym) {
    case 0xFF95: return hid::kKp7;    // XK_KP_Home
    case 0xFF96: return hid::kKp4;    // XK_KP_Left
    case 0xFF97: return hid::kKp8;    // XK_KP_Up
    case 0xFF98: return hid::kKp6;    // XK_KP_Right
    case 0xFF99: return hid::kKp2;    // XK_KP_Down
    case 0xFF9A: return hid::kKp9;    // XK_KP_Prior / Page_Up
    case 0xFF9B: return hid::kKp3;    // XK_KP_Next / Page_Down
    case 0xFF9C: return hid::kKp1;    // XK_KP_End
    case 0xFF9D: return hid::kKp5;    // XK_KP_Begin
    case 0xFF9E: return hid::kKp0;    // XK_KP_Insert
    case 0xFF9F: return hid::kKpDot;  // XK_KP_Delete
    case 0xFE03: return hid::kRAlt;   // XK_ISO_Level3_Shift (AltGr)
    default: break;
  }
  return hid::kNone;
}

uint32_t x11KeySymFromHid(uint16_t h) {
  for (auto& r : kRows) if (r.hid == h) return r.x11Sym;
  return 0;
}

}  // namespace osyn
