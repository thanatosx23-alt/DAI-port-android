// Host harness for the kernel's symbolic links (app/src/main/cpp/warden_symlinks.cc), run by
// tools/dai/test_dai_tools.py. On stdin, paths without spaces:
//
//   canonical <path>        "canonical <p>" or "canonical none" ("canonical " for "")
//   add <name> <target>     "add ok" or "add fail"
//   remove <name>           "remove ok" or "remove fail"
//   resolve <path>          "resolve <p>" or "resolve none"
//   size                    "size <n>"

#include <iostream>
#include <sstream>
#include <string>

#include "warden_symlinks.h"

int main() {
  warden::symlinks::Table table;
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd, a, b;
    in >> cmd >> a >> b;
    if (cmd == "canonical") {
      const auto c = warden::symlinks::Canonical(a);
      std::cout << "canonical " << (c ? *c : "none") << "\n";
    } else if (cmd == "add") {
      std::cout << "add " << (table.Add(a, b) ? "ok" : "fail") << "\n";
    } else if (cmd == "remove") {
      std::cout << "remove " << (table.Remove(a) ? "ok" : "fail") << "\n";
    } else if (cmd == "resolve") {
      const auto r = table.Resolve(a);
      std::cout << "resolve " << (r ? *r : "none") << "\n";
    } else if (cmd == "size") {
      std::cout << "size " << table.size() << "\n";
    } else {
      std::cout << "unknown " << cmd << "\n";
    }
  }
  return 0;
}
