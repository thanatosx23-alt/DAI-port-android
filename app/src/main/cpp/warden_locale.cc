// The console's language codes. See warden_locale.h.

#include "warden_locale.h"

#include <cctype>
#include <string>

namespace warden::locale {

uint32_t LanguageCode(std::string_view word) {
  std::string w;
  for (char c : word) w.push_back(char(std::tolower(uint8_t(c))));
  struct Entry {
    const char* word;
    uint32_t code;
  };
  static constexpr Entry kCodes[] = {
      {"en", 1},  {"ja", 2},     {"de", 3},  {"fr", 4},     {"es", 5},     {"it", 6},
      {"ko", 7},  {"zh", 8},     {"zh-tw", 8}, {"pt", 9},   {"pt-br", 9},  {"zh-cn", 10},
      {"pl", 11}, {"ru", 12},
  };
  for (const Entry& e : kCodes) {
    if (w == e.word) return e.code;
  }
  return 1;
}

}  // namespace warden::locale
