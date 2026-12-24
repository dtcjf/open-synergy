#include "I18n.h"
#include "Types.h"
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

#ifndef _WIN32
bool startsWithZhCI(const char* s) {
  if (!s || !s[0] || !s[1]) return false;
  char c0 = (s[0] >= 'A' && s[0] <= 'Z') ? char(s[0] - 'A' + 'a') : s[0];
  char c1 = (s[1] >= 'A' && s[1] <= 'Z') ? char(s[1] - 'A' + 'a') : s[1];
  return c0 == 'z' && c1 == 'h';
}
#endif
}  // namespace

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
          if (startsWithZhCI(buf)) res = Lang::Zh;
        }
      }
    }
    CFRelease(langs);
    return res;
  }
  return Lang::En;
#else
  const char* env = std::getenv("LC_ALL");
  if (!env || !*env) env = std::getenv("LC_MESSAGES");
  if (!env || !*env) env = std::getenv("LANG");
  if (startsWithZhCI(env)) return Lang::Zh;
  return Lang::En;
#endif
}

Lang currentLang() { return Lang(g_lang.load(std::memory_order_acquire)); }

void setLang(Lang l) { g_lang.store(int(l), std::memory_order_release); }

std::string normalizeLangPref(const std::string& pref) {
  return osyn::normalizeLanguage(pref);
}

void setLangFromConfig(const std::string& pref) {
  std::string norm = normalizeLangPref(pref);
  if (norm == "zh") setLang(Lang::Zh);
  else if (norm == "en") setLang(Lang::En);
  else setLang(detectSystemLang());
}

bool isChinese() { return currentLang() == Lang::Zh; }

int langPrefToIndex(const std::string& pref) {
  std::string norm = normalizeLangPref(pref);
  if (norm == "zh") return 1;
  if (norm == "en") return 2;
  return 0;
}

std::string langPrefFromIndex(int idx) {
  if (idx == 1) return "zh";
  if (idx == 2) return "en";
  return "auto";
}

std::string langPrefDisplayName(const std::string& pref) {
  std::string norm = normalizeLangPref(pref);
  if (norm == "zh") return u8"简体中文";
  if (norm == "en") return "English";
  if (isChinese()) {
    return detectSystemLang() == Lang::Zh ? u8"跟随系统 (简体中文)" : u8"跟随系统 (English)";
  }
  return detectSystemLang() == Lang::Zh ? "System Auto (简体中文)" : "System Auto (English)";
}

}  // namespace osyn::i18n
