// Host harness for the module registry (app/src/main/cpp/warden_modules.cc). Built and
// run by tools/dai/test_dai_tools.py on synthetic modules: commands on stdin, a
// transcript on stdout that the test checks.
//
//   add <dir> <file>      read a module's layout from <dir>/<file> and add it
//   publish               fill the indirect-call directory
//   exec                  attach the executable (loaded at boot)
//   load <guest path>     XexLoadImage
//   unload <file>         XexUnloadImage of that module's handle
//   handle <name>         XexGetModuleHandle ("-" for none)
//   proc <file|-> <n>     XexGetProcedureAddress by ordinal n (0x.. or decimal)
//   procname <file|-> <s> ... by name
//   slot <address>        the indirect-call slot for a guest address
//   ldr <file>            the module's loader entry fields
//
// Guest memory is a reserved 4 GB mapping, as the runtime's; the guest heap a bump
// allocator; a call into guest code is recorded, and re-enters the registry (as a
// DllMain asking for its own handle would) to show no lock is held across it.

#include <sys/mman.h>

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "warden_modules.h"

using warden::modules::Registry;

namespace {

uint8_t* g_memory = nullptr;
uint32_t g_heap = 0x70000000;
std::string g_dir;
Registry* g_registry = nullptr;

bool ReadFile(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), {});
  return true;
}

uint32_t Be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

// A module's handle as the title would hold it: the last one it got, kept after the
// module is unloaded (a stale handle), as a title that keeps it would.
std::map<std::string, uint32_t> g_handles;

uint32_t HandleOf(const std::string& file) {
  if (file == "-") return 0;
  uint32_t h = 0;
  if (g_registry->GetHandle(file, &h) == 0) g_handles[file] = h;
  auto it = g_handles.find(file);
  return it == g_handles.end() ? 0 : it->second;
}

}  // namespace

int main() {
  g_memory = static_cast<uint8_t*>(mmap(nullptr, 0x100000000ull, PROT_READ | PROT_WRITE,
                                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  if (g_memory == MAP_FAILED) {
    std::perror("mmap");
    return 1;
  }
  Registry::Host host;
  host.read_file = [](const std::string& file, std::vector<uint8_t>& out) {
    // The disc's names are mixed case; the registry asks by lower-case name.
    std::ifstream list(g_dir + "/names.txt");
    std::string name;
    while (list >> name) {
      if (warden::modules::FileNameOf(name) == file) return ReadFile(g_dir + "/" + name, out);
    }
    return false;
  };
  host.memory = []() { return g_memory; };
  host.allocate = [](uint32_t size) {
    const uint32_t at = g_heap;
    g_heap += (size + 15) & ~15u;
    return at;
  };
  host.bind_variables = [](const std::vector<warden::XexImport>& imports) {
    int variables = 0;
    for (const auto& i : imports) variables += i.variable;
    std::printf("bind %zu records, %d type 0\n", imports.size(), variables);
  };
  host.call = [](uint32_t address, uint32_t r3, uint32_t r4, uint32_t r5) {
    uint32_t self = 0;
    for (const auto& l : g_registry->layouts()) {
      if (l.entry_point == address) g_registry->GetHandle(l.file, &self);
    }
    std::printf("call %08X (%08X, %u, %u) count %u, own handle %s\n", address, r3, r4, r5,
                g_registry->LoadCount(r3), self == r3 ? "matches" : "differs");
  };
  Registry registry(host);
  g_registry = &registry;

  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "add") {
      std::string dir, file;
      in >> dir >> file;
      g_dir = dir;
      std::vector<uint8_t> xex;
      warden::modules::Layout layout;
      std::string error;
      if (!ReadFile(dir + "/" + file, xex)) {
        std::printf("add %s: unreadable\n", file.c_str());
      } else if (!warden::modules::ReadLayout(file, xex.data(), xex.size(), layout, &error)) {
        std::printf("add %s: %s\n", file.c_str(), error.c_str());
      } else {
        std::printf("layout %s exe %d dll %d base %08X size %X entry %08X code %08X+%X exports %zu/%zu\n",
                    layout.file.c_str(), layout.executable, layout.dll, layout.base, layout.size,
                    layout.entry_point, layout.code_base, layout.code_size,
                    layout.exports.by_ordinal.size(), layout.exports.by_name.size());
        const std::string name = layout.file;
        if (!registry.Add(std::move(layout), &error)) {
          std::printf("add %s: %s\n", name.c_str(), error.c_str());
        } else {
          for (const auto& l : registry.layouts()) {
            if (l.file == name) std::printf("added %s table %08X\n", name.c_str(), l.table);
          }
        }
      }
    } else if (cmd == "publish") {
      registry.PublishWindows();
      std::printf("published\n");
    } else if (cmd == "exec") {
      const uint32_t h = registry.AttachExecutable();
      std::printf("exec handle %s count %u\n", h ? "set" : "none", registry.LoadCount(h));
    } else if (cmd == "load") {
      std::string path;
      std::getline(in >> std::ws, path);
      uint32_t h = 0;
      const uint32_t status = registry.Load(path, &h);
      std::printf("load %s -> %08X count %u\n", path.c_str(), status, registry.LoadCount(h));
    } else if (cmd == "unload") {
      std::string file;
      in >> file;
      const uint32_t h = HandleOf(file);
      const uint32_t status = registry.Unload(h ? h : 0xDEAD0000);
      std::printf("unload %s -> %08X count %u\n", file.c_str(), status, registry.LoadCount(h));
    } else if (cmd == "handle") {
      std::string name;
      in >> name;
      uint32_t h = 0;
      const uint32_t status = registry.GetHandle(name == "-" ? "" : name, &h);
      std::printf("handle %s -> %08X %s\n", name.c_str(), status, h ? "set" : "none");
    } else if (cmd == "proc" || cmd == "procname") {
      std::string file, what;
      in >> file >> what;
      uint32_t address = 0, status;
      if (cmd == "proc") {
        status = registry.GetProcedure(HandleOf(file), uint32_t(std::strtoul(what.c_str(), nullptr, 0)),
                                       nullptr, &address);
      } else {
        status = registry.GetProcedure(HandleOf(file), 0, what.c_str(), &address);
      }
      std::printf("%s %s %s -> %08X %08X\n", cmd.c_str(), file.c_str(), what.c_str(), status, address);
    } else if (cmd == "slot") {
      std::string what;
      in >> what;
      const uint32_t address = uint32_t(std::strtoul(what.c_str(), nullptr, 0));
      PPCFunc** slot = WardenFunctionSlot(g_memory, address);
      const uint64_t offset = uint64_t(reinterpret_cast<uint8_t*>(slot) - g_memory);
      if (offset < 0x100000000ull) {
        std::printf("slot %08X -> %08" PRIX64 "\n", address, offset);
      } else {
        std::printf("slot %08X -> null\n", address);
      }
    } else if (cmd == "ldr") {
      std::string file;
      in >> file;
      const uint32_t h = HandleOf(file);
      if (!h) {
        std::printf("ldr %s: not loaded\n", file.c_str());
        continue;
      }
      const uint8_t* p = g_memory + h;
      std::string name;
      const uint32_t buffer = Be32(p + 0x2C + 4);
      const uint32_t length = (p[0x2C] << 8) | p[0x2D];
      for (uint32_t i = 0; i < length; i += 2) name += char(g_memory[buffer + i + 1]);
      std::printf("ldr %s base %08X size %X entry %08X count %u name %s self-linked %d\n",
                  file.c_str(), Be32(p + 0x18), Be32(p + 0x20), Be32(p + 0x3C),
                  (p[0x40] << 8) | p[0x41], name.c_str(), Be32(p) == h && Be32(p + 4) == h);
    } else if (!cmd.empty()) {
      std::printf("unknown command %s\n", cmd.c_str());
    }
  }
  return 0;
}
