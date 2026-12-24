#pragma once
#include <string>

namespace osyn::i18n {

enum class Lang { Zh, En };

Lang detectSystemLang();
Lang currentLang();
void setLang(Lang l);
void setLangFromConfig(const std::string& pref);  // "auto", "zh", "en"
bool isChinese();

// Concise inline bilingual selector: returns zh or en depending on active language.
inline const char* tr(const char* zh, const char* en) {
  return isChinese() ? zh : en;
}

}  // namespace osyn::i18n
