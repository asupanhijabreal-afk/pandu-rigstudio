// Interface language, English is the source text, Indonesian comes from
// i18n_id.inc.
//   T("Load template")                       -> "Muat template" (id) / "Load template" (en)
//   T("{n} joints selected", {{"n", "3"}})   -> placeholders in {braces}
#pragma once
#include <string>
#include <utility>
#include <initializer_list>

enum class Lang { EN, ID };
extern Lang g_lang;
void setLang(Lang l);   // also remembered in the settings
const char* T(const char* en);
std::string T(const char* en, std::initializer_list<std::pair<const char*, std::string>> vars);
