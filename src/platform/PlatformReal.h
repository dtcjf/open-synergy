#pragma once
#include "Platform.h"
#include <memory>

namespace osyn {
// Implemented by MacPlatform.mm (macOS) and WinPlatform.cpp (Windows).
std::unique_ptr<IScreenInfo> createRealScreenInfo();
std::unique_ptr<IInputInjector> createRealInjector();
std::unique_ptr<IInputCapture> createRealCapture(Engine& engine);
std::unique_ptr<IClipboard> createRealClipboard();
}  // namespace osyn
