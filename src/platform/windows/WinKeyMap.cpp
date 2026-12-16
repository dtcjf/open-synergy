// Windows key mapping lives in core/KeyMap.cpp (pure data tables);
// this translation unit anchors future Win7-specific additions.
#include "KeyMap.h"
namespace osyn { namespace { volatile int kWinKeyMapAnchor = 0; } }
