// Host harness for the console's language codes (app/src/main/cpp/warden_locale.cc), run
// by tools/dai/test_dai_tools.py: one word per stdin line ("-" for none), "<word> <code>"
// out.

#include <cstdio>
#include <iostream>
#include <string>

#include "warden_locale.h"

int main() {
  std::string word;
  while (std::getline(std::cin, word)) {
    std::printf("%s %u\n", word.c_str(),
                warden::locale::LanguageCode(word == "-" ? std::string() : word));
  }
  return 0;
}
