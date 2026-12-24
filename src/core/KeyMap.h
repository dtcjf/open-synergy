#pragma once
#include <cstdint>

namespace osyn {

// USB HID keyboard usage IDs (page 0x07) are the canonical wire format.
// Consumer/Media virtual keys use high bit 0x8000 | usage.
namespace hid {
constexpr uint16_t kNone = 0x0000;
constexpr uint16_t kA = 0x04, kB = 0x05, kC = 0x06, kD = 0x07, kE = 0x08, kF = 0x09, kG = 0x0A,
                   kH = 0x0B, kI = 0x0C, kJ = 0x0D, kK = 0x0E, kL = 0x0F, kM = 0x10, kN = 0x11,
                   kO = 0x12, kP = 0x13, kQ = 0x14, kR = 0x15, kS = 0x16, kT = 0x17, kU = 0x18,
                   kV = 0x19, kW = 0x1A, kX = 0x1B, kY = 0x1C, kZ = 0x1D;
constexpr uint16_t k1 = 0x1E, k2 = 0x1F, k3 = 0x20, k4 = 0x21, k5 = 0x22, k6 = 0x23, k7 = 0x24,
                   k8 = 0x25, k9 = 0x26, k0 = 0x27;
constexpr uint16_t kEnter = 0x28, kEscape = 0x29, kBackspace = 0x2A, kTab = 0x2B, kSpace = 0x2C;
constexpr uint16_t kMinus = 0x2D, kEqual = 0x2E, kLeftBracket = 0x2F, kRightBracket = 0x30;
constexpr uint16_t kBackslash = 0x31, kSemicolon = 0x33, kQuote = 0x34, kGrave = 0x35;
constexpr uint16_t kComma = 0x36, kPeriod = 0x37, kSlash = 0x38, kCapsLock = 0x39;
constexpr uint16_t kF1 = 0x3A, kF2 = 0x3B, kF3 = 0x3C, kF4 = 0x3D, kF5 = 0x3E, kF6 = 0x3F,
                   kF7 = 0x40, kF8 = 0x41, kF9 = 0x42, kF10 = 0x43, kF11 = 0x44, kF12 = 0x45;
constexpr uint16_t kPrintScreen = 0x46, kScrollLock = 0x47, kPause = 0x48, kInsert = 0x49;
constexpr uint16_t kHome = 0x4A, kPageUp = 0x4B, kDelete = 0x4C, kEnd = 0x4D, kPageDown = 0x4E;
constexpr uint16_t kRight = 0x4F, kLeft = 0x50, kDown = 0x51, kUp = 0x52;
constexpr uint16_t kNumLock = 0x53, kKpDivide = 0x54, kKpMultiply = 0x55, kKpMinus = 0x56,
                   kKpPlus = 0x57, kKpEnter = 0x58, kKp1 = 0x59, kKp2 = 0x5A, kKp3 = 0x5B,
                   kKp4 = 0x5C, kKp5 = 0x5D, kKp6 = 0x5E, kKp7 = 0x5F, kKp8 = 0x60,
                   kKp9 = 0x61, kKp0 = 0x62, kKpDot = 0x63;
constexpr uint16_t kNonUSBackslash = 0x64, kMenu = 0x65;
constexpr uint16_t kF13 = 0x68, kF14 = 0x69, kF15 = 0x6A, kF16 = 0x6B, kF17 = 0x6C, kF18 = 0x6D,
                   kF19 = 0x6E, kF20 = 0x6F, kF21 = 0x70, kF22 = 0x71, kF23 = 0x72, kF24 = 0x73;

constexpr uint16_t kLCtrl = 0xE0, kLShift = 0xE1, kLAlt = 0xE2, kLGui = 0xE3;
constexpr uint16_t kRCtrl = 0xE4, kRShift = 0xE5, kRAlt = 0xE6, kRGui = 0xE7;

// Consumer/Media virtual HID usages (P1).
constexpr uint16_t kMediaMute      = 0x8001;
constexpr uint16_t kMediaVolUp     = 0x8002;
constexpr uint16_t kMediaVolDown   = 0x8003;
constexpr uint16_t kMediaPlayPause = 0x8004;
constexpr uint16_t kMediaNext      = 0x8005;
constexpr uint16_t kMediaPrev      = 0x8006;
constexpr uint16_t kMediaStop      = 0x8007;

// modifier bitmask bits (same order as HID E0..E7)
constexpr uint16_t modLCtrl = 1 << 0, modLShift = 1 << 1, modLAlt = 1 << 2, modLGui = 1 << 3;
constexpr uint16_t modRCtrl = 1 << 4, modRShift = 1 << 5, modRAlt = 1 << 6, modRGui = 1 << 7;
}  // namespace hid

inline bool isMediaHid(uint16_t h) { return (h & 0x8000u) != 0; }

uint16_t modifierBit(uint16_t hidUsage);  // 0 if not a modifier
uint16_t swapCmdCtrlHid(uint16_t hidUsage);  // swaps LCtrl<->LGui, RCtrl<->RGui

// macOS virtual keycodes (kVK_*) <-> HID
uint16_t hidFromMacVk(int macVk);
int macVkFromHid(uint16_t hid);
// macOS NX_KEYTYPE_* (media keys) <-> HID
uint16_t hidFromMacMediaKey(int nxKeyType);
int macMediaKeyFromHid(uint16_t hid);

// Windows virtual-key codes <-> HID, and Set-1 scan codes for SendInput injection
uint16_t hidFromWinVk(int vk);
int winVkFromHid(uint16_t hid);                       // 0 if unsupported
int winScanFromHid(uint16_t hid, bool& extended);     // -1 if unsupported

// Linux X11 KeySym <-> HID
uint16_t hidFromX11KeySym(uint32_t sym);
uint32_t x11KeySymFromHid(uint16_t hid);

}  // namespace osyn
