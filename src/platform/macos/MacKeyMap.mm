// macOS key mapping lives in core/KeyMap.cpp (pure data tables);
// this translation unit is kept so the macOS keymap has a home for
// future platform-specific additions (e.g. ISO keyboard variants).
#include "KeyMap.h"
namespace osyn { namespace { volatile int kMacKeyMapAnchor = 0; } }
