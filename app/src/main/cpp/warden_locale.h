// The console's language and locale as the runtime reports them: XConfig's language
// setting (ExGetXConfigSetting, warden_imports_kernel.cc), XamGetLanguage and
// XamGetLocaleEx (warden_imports_xam_info.cc).
//
// The language is the app's option, files/language: a word, one of the codes below.
// Inquisition's discs carry more languages than Origins' three, so every language the
// console has a code for is accepted; anything else is English.
#ifndef WARDEN_LOCALE_H_
#define WARDEN_LOCALE_H_

#include <cstdint>
#include <string_view>

namespace warden::locale {

// The console's language code for a word (case-insensitive): en 1, ja 2, de 3, fr 4,
// es 5, it 6, ko 7, zh 8 (traditional; also zh-tw), pt 9 (also pt-br), zh-cn 10, pl 11,
// ru 12. Anything else, and nothing, is 1.
uint32_t LanguageCode(std::string_view word);

// The console's country (XConfig's user country): the United States, which is what the
// runtime's XConfig reports, and its locale id (XamGetLocaleEx).
constexpr uint32_t kCountryUnitedStates = 103;
constexpr uint32_t kLocaleUnitedStates = 36;

}  // namespace warden::locale

namespace warden {
// The language code the app's option chose, read once (warden_imports_kernel.cc).
uint32_t ConsoleLanguage();
}  // namespace warden

#endif  // WARDEN_LOCALE_H_
