#include "I18n.h"
#include <atomic>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace osyn::i18n {
namespace {
std::atomic<int> g_lang{int(Lang::Zh)};
}

Lang detectSystemLang() {
#ifdef _WIN32
  LANGID id = GetUserDefaultUILanguage();
  if ((id & 0x3FF) == LANG_CHINESE) return Lang::Zh;
  return Lang::En;
#elif defined(__APPLE__)
  CFArrayRef langs = CFLocaleCopyPreferredLanguages();
  if (langs) {
    Lang res = Lang::En;
    if (CFArrayGetCount(langs) > 0) {
      CFStringRef first = static_cast<CFStringRef>(CFArrayGetValueAtIndex(langs, 0));
      if (first) {
        char buf[32] = {};
        if (CFStringGetCString(first, buf, sizeof(buf), kCFStringEncodingUTF8)) {
          if (std::strncmp(buf, "zh", 2) == 0) res = Lang::Zh;
        }
      }
    }
    CFRelease(langs);
    return res;
  }
  return Lang::En;
#else
  const char* env = std::getenv("LANG");
  if (env && std::strncmp(env, "zh", 2) == 0) return Lang::Zh;
  return Lang::En;
#endif
}

Lang currentLang() { return Lang(g_lang.load(std::memory_order_acquire)); }

void setLang(Lang l) { g_lang.store(int(l), std::memory_order_release); }

void setLangFromConfig(const std::string& pref) {
  if (pref == "zh") setLang(Lang::Zh);
  else if (pref == "en") setLang(Lang::En);
  else setLang(detectSystemLang());
}

bool isChinese() { return currentLang() == Lang::Zh; }

}  // namespace osyn::i18n
