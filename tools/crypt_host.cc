// Host harness for XeCryptSha (app/src/main/cpp/warden_crypt.cc), run by
// tools/dai/test_dai_tools.py. One line per call on stdin:
//
//   sha <a hex or -> <b hex or -> <c hex or -> <output size, decimal>
//
// prints the output buffer in hex (four sentinel 0xEE bytes after it); an input of "-" is a
// null pointer of size 0, "null<N>" a null pointer of size N (decimal).

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "warden_crypt.h"

namespace {

std::vector<uint8_t> Bytes(const std::string& hex) {
  std::vector<uint8_t> out;
  if (hex == "-" || hex.rfind("null", 0) == 0) return out;
  for (size_t i = 0; i + 1 < hex.size(); i += 2) {
    out.push_back(uint8_t(std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16)));
  }
  return out;
}

}  // namespace

int main() {
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd, a, b, c;
    unsigned size = 0;
    in >> cmd >> a >> b >> c >> size;
    const auto va = Bytes(a), vb = Bytes(b), vc = Bytes(c);
    auto span = [](const std::string& text, const std::vector<uint8_t>& v) {
      if (text.rfind("null", 0) == 0) {
        return warden::crypt::Span{nullptr, uint32_t(std::strtoul(text.c_str() + 4, nullptr, 10))};
      }
      return warden::crypt::Span{text == "-" ? nullptr : v.data(), uint32_t(v.size())};
    };
    // Sentinel bytes past the requested size show what was not written.
    std::vector<uint8_t> out(size + 4, 0xEE);
    warden::crypt::Sha(span(a, va), span(b, vb), span(c, vc), out.data(), size);
    std::string text;
    char hex[4];
    for (uint8_t x : out) {
      std::snprintf(hex, sizeof(hex), "%02x", x);
      text += hex;
    }
    std::printf("sha %s\n", text.c_str());
  }
  return 0;
}
