#pragma once
#include <string>

namespace osyn::i18n {

enum class Lang { Zh, En };

Lang detectSystemLang();
Lang currentLang();
void setLang(Lang l);
std::string normalizeLangPref(const std::string& pref);  // returns "auto", "zh", or "en"
void setLangFromConfig(const std::string& pref);         // "auto", "zh", "zh-CN", "en", "en-US"
bool isChinese();

// Shared dropdown/popup index mapping: 0 = auto, 1 = zh, 2 = en.
int langPrefToIndex(const std::string& pref);
std::string langPrefFromIndex(int idx);
std::string langPrefDisplayName(const std::string& pref);

// Concise inline bilingual selector: returns zh or en depending on active language.
inline const char* tr(const char* zh, const char* en) {
  return isChinese() ? zh : en;
}

}  // namespace osyn::i18n
