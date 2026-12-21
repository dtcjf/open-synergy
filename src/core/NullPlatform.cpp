#include "Platform.h"
#include "PlatformReal.h"

namespace osyn {

std::unique_ptr<IScreenInfo> createScreenInfo(Backend backend, int fallbackW, int fallbackH) {
  if (backend == Backend::Null) return std::make_unique<NullScreenInfo>(fallbackW, fallbackH);
  return createRealScreenInfo();
}

std::unique_ptr<IInputInjector> createInjector(Backend backend) {
  if (backend == Backend::Null) return std::make_unique<NullInjector>();
  return createRealInjector();
}

std::unique_ptr<IInputCapture> createCapture(Backend backend, Engine& engine) {
  if (backend == Backend::Null) return std::make_unique<NullCapture>();
  return createRealCapture(engine);
}

std::unique_ptr<IClipboard> createClipboard(Backend backend) {
  if (backend == Backend::Null) return std::make_unique<NullClipboard>();
  return createRealClipboard();
}

}  // namespace osyn
