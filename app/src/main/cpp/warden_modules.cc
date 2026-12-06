// The title's modules. See warden_modules.h.

#include "warden_modules.h"

#include <algorithm>
#include <cctype>
#include <cstring>

// The directory the indirect-call lookup reads (warden_module_table.h). Exported: the
// game's code, a library of its own, reads it too.
extern "C" __attribute__((visibility("default"))) WardenModuleWindow warden_module_windows[256] = {};

namespace warden::modules {

namespace {

constexpr uint32_t kTableAlignment = 0x10000;
constexpr uint32_t kScnCntCode = 0x20;

uint32_t Be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
uint32_t Le32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
uint16_t Le16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
void PutBe32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}
void PutBe16(uint8_t* p, uint16_t v) {
  p[0] = uint8_t(v >> 8);
  p[1] = uint8_t(v);
}

// Whether [offset, offset + length) lies inside a buffer of `size` bytes, overflow-safe.
bool Inside(uint64_t offset, uint64_t length, uint64_t size) {
  return offset <= size && length <= size - offset;
}

uint64_t TableEnd(const Layout& l) {
  return uint64_t(l.table) + uint64_t(l.code_size) * 2;
}

}  // namespace

std::string FileNameOf(std::string_view guest_path) {
  const size_t cut = guest_path.find_last_of("\\/:");
  std::string name(cut == std::string_view::npos ? guest_path : guest_path.substr(cut + 1));
  for (char& c : name) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  return name;
}

bool CodeRange(const std::vector<uint8_t>& image, uint32_t base, uint32_t& code_base,
               uint32_t& code_size) {
  const size_t n = image.size();
  if (n < 0x40 || image[0] != 'M' || image[1] != 'Z') {
    return false;
  }
  const uint32_t pe = Le32(&image[0x3C]);
  if (!Inside(pe, 24, n) || std::memcmp(&image[pe], "PE\0\0", 4) != 0) {
    return false;
  }
  const uint16_t count = Le16(&image[pe + 6]);
  const uint16_t optional = Le16(&image[pe + 20]);
  const uint64_t table = uint64_t(pe) + 24 + optional;
  uint64_t lo = UINT64_MAX, hi = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint64_t h = table + 40ull * i;
    if (!Inside(h, 40, n)) {
      return false;
    }
    const uint32_t size = Le32(&image[h + 8]);
    const uint32_t rva = Le32(&image[h + 12]);
    const uint32_t flags = Le32(&image[h + 36]);
    if (flags & kScnCntCode) {
      lo = std::min<uint64_t>(lo, rva);
      hi = std::max<uint64_t>(hi, uint64_t(rva) + size);
    }
  }
  if (hi <= lo || hi > n) {
    return false;
  }
  code_base = uint32_t(base + lo);
  code_size = uint32_t(hi - lo);
  return true;
}

Exports ReadExports(const std::vector<uint8_t>& image, const XexImage& info) {
  Exports e;
  const uint64_t n = image.size();
  const uint32_t base = info.base;

  // First, as Xenia: the XEX export table - {magic[3], module number[2], version[3],
  // image base >> 16, count, ordinal base, offsets[count]}, big-endian. An ordinal's
  // address is its offset plus the image base; a zero offset is an unused ordinal.
  if (info.export_table >= base) {
    const uint64_t t = uint64_t(info.export_table) - base;
    if (Inside(t, 0x2C, n)) {
      const uint32_t high = Be32(&image[t + 0x20]);
      const uint32_t count = Be32(&image[t + 0x24]);
      const uint32_t first = Be32(&image[t + 0x28]);
      if (count <= 0x10000 && Inside(t + 0x2C, uint64_t(count) * 4, n)) {
        for (uint32_t i = 0; i < count; ++i) {
          const uint32_t offset = Be32(&image[t + 0x2C + 4ull * i]);
          if (offset) {
            e.by_ordinal[first + i] = offset + (high << 16);
          }
        }
      }
    }
  }

  // Then the PE export directory (little-endian), whose AddressOf* fields Xenia reads as
  // offsets from the directory itself. It gives the names; and ordinals too, by index,
  // when there is no XEX table.
  if (info.pe_exports_offset && Inside(info.pe_exports_offset, 0x28, n)) {
    const uint64_t d = info.pe_exports_offset;
    const uint32_t functions = Le32(&image[d + 0x14]);
    const uint32_t names = Le32(&image[d + 0x18]);
    const uint64_t function_table = d + Le32(&image[d + 0x1C]);
    const uint64_t name_table = d + Le32(&image[d + 0x20]);
    const uint64_t ordinal_table = d + Le32(&image[d + 0x24]);
    if (functions <= 0x10000 && names <= 0x10000 &&
        Inside(function_table, uint64_t(functions) * 4, n)) {
      const bool ordinals_from_pe = e.by_ordinal.empty();
      for (uint32_t i = 0; i < functions && ordinals_from_pe; ++i) {
        const uint32_t rva = Le32(&image[function_table + 4ull * i]);
        if (rva) {
          e.by_ordinal[i] = base + rva;
        }
      }
      if (Inside(name_table, uint64_t(names) * 4, n) &&
          Inside(ordinal_table, uint64_t(names) * 2, n)) {
        for (uint32_t i = 0; i < names; ++i) {
          const uint64_t name = d + Le32(&image[name_table + 4ull * i]);
          const uint16_t index = Le16(&image[ordinal_table + 2ull * i]);
          if (name >= n || index >= functions) {
            continue;
          }
          const void* end = std::memchr(&image[name], 0, size_t(n - name));
          if (!end) {
            continue;
          }
          e.by_name[std::string(reinterpret_cast<const char*>(&image[name]))] =
              base + Le32(&image[function_table + 4ull * index]);
        }
      }
    }
  }
  return e;
}

bool ReadLayout(const std::string& file_name, const uint8_t* xex, size_t xex_size, Layout& out,
                std::string* error) {
  std::vector<uint8_t> image;
  const XexImage info = LoadXex(xex, xex_size, image);
  if (!info.loaded) {
    *error = file_name + ": " + info.error;
    return false;
  }
  out = Layout();
  out.file = FileNameOf(file_name);
  out.executable = out.file == "default.xex";
  out.dll = info.is_dll;
  out.base = info.base;
  out.size = info.size;
  out.entry_point = info.entry_point;
  if (!CodeRange(image, info.base, out.code_base, out.code_size)) {
    *error = file_name + ": no PE code sections in the image";
    return false;
  }
  out.exports = ReadExports(image, info);
  for (const XexImport& i : info.imports) {
    if (!i.variable && i.ordinal == 0x01A5 && FileNameOf(i.library) == "xboxkrnl.exe") {
      out.c_specific_thunks.push_back(i.slot);
    }
  }
  return true;
}

bool Registry::Add(Layout layout, std::string* error) {
  std::lock_guard<std::mutex> lock(mutex_);
  const uint64_t image_end = uint64_t(layout.base) + layout.size;
  layout.table = uint32_t((image_end + kTableAlignment - 1) & ~uint64_t(kTableAlignment - 1));
  const uint64_t code_end = uint64_t(layout.code_base) + layout.code_size;
  if (layout.base < 0x80000000u || TableEnd(layout) > kImageRegionEnd) {
    *error = layout.file + ": its image and call table do not fit 80000000-8FFFFFFF";
    return false;
  }
  if (layout.code_base < layout.base || code_end > image_end || !layout.code_size) {
    *error = layout.file + ": its code is not inside its image";
    return false;
  }
  for (const Layout& other : layouts_) {
    if (other.file == layout.file) {
      *error = layout.file + ": added twice";
      return false;
    }
    if (layout.base < TableEnd(other) && other.base < TableEnd(layout)) {
      char text[160];
      std::snprintf(text, sizeof(text), "%s (%08X-%08llX) overlaps %s (%08X-%08llX)",
                    layout.file.c_str(), layout.base,
                    static_cast<unsigned long long>(TableEnd(layout)), other.file.c_str(),
                    other.base, static_cast<unsigned long long>(TableEnd(other)));
      *error = text;
      return false;
    }
    const uint32_t a0 = layout.code_base >> 24, a1 = uint32_t((code_end - 1) >> 24);
    const uint32_t b0 = other.code_base >> 24,
                   b1 = uint32_t((uint64_t(other.code_base) + other.code_size - 1) >> 24);
    if (a0 <= b1 && b0 <= a1) {
      *error = layout.file + " and " + other.file + ": code in the same 16 MB window";
      return false;
    }
  }
  layouts_.push_back(std::move(layout));
  states_.emplace_back();
  return true;
}

void Registry::PublishWindows() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::memset(warden_module_windows, 0, sizeof(warden_module_windows));
  for (const Layout& l : layouts_) {
    const uint32_t end = l.code_base + l.code_size;
    for (uint32_t w = l.code_base >> 24; w <= (end - 1) >> 24; ++w) {
      warden_module_windows[w] = {l.table, l.code_base, end};
    }
  }
}

int Registry::Find(std::string_view file) const {
  for (size_t i = 0; i < layouts_.size(); ++i) {
    if (layouts_[i].file == file) {
      return int(i);
    }
  }
  return -1;
}

int Registry::FindHandle(uint32_t handle) const {
  for (size_t i = 0; i < states_.size(); ++i) {
    if (handle && states_[i].ldr == handle) {
      return int(i);
    }
  }
  return -1;
}

// A loader entry and the module's name (UTF-16BE) after it, in guest memory. Its list
// links point at itself: an empty list, as a module alone in one.
uint32_t Registry::MakeLoaderEntry(int index) {
  const Layout& l = layouts_[size_t(index)];
  const uint32_t name_bytes = uint32_t(l.file.size() * 2);
  const uint32_t entry = host_.allocate(kLdrSize + name_bytes + 2);
  if (!entry) {
    return 0;
  }
  uint8_t* p = host_.memory() + entry;
  for (uint32_t link = 0; link < 0x18; link += 8) {
    PutBe32(p + link, entry + link);
    PutBe32(p + link + 4, entry + link);
  }
  PutBe32(p + kLdrDllBase, l.base);
  PutBe32(p + kLdrImageBase, l.base);
  PutBe32(p + kLdrImageSize, l.size);
  for (uint32_t field : {kLdrFullDllName, kLdrBaseDllName}) {
    PutBe16(p + field, uint16_t(name_bytes));
    PutBe16(p + field + 2, uint16_t(name_bytes + 2));
    PutBe32(p + field + 4, entry + kLdrSize);
  }
  PutBe32(p + kLdrFullImageSize, l.size);
  PutBe32(p + kLdrEntryPoint, l.entry_point);
  PutBe16(p + kLdrModuleIndex, uint16_t(index));
  PutBe32(p + kLdrDllBaseOriginal, l.base);
  for (size_t i = 0; i < l.file.size(); ++i) {
    PutBe16(p + kLdrSize + 2 * i, uint16_t(static_cast<unsigned char>(l.file[i])));
  }
  return entry;
}

uint32_t Registry::AttachExecutable() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (size_t i = 0; i < layouts_.size(); ++i) {
    if (!layouts_[i].executable) {
      continue;
    }
    if (!states_[i].ldr) {
      states_[i].ldr = MakeLoaderEntry(int(i));
      if (!states_[i].ldr) {
        return 0;
      }
      PutBe16(host_.memory() + states_[i].ldr + kLdrLoadCount, 1);
    }
    states_[i].image_loaded = true;
    return states_[i].ldr;
  }
  return 0;
}

uint16_t Registry::LoadCount(uint32_t handle) const {
  if (!handle) {
    return 0;
  }
  const uint8_t* p = host_.memory() + handle + kLdrLoadCount;
  return uint16_t((p[0] << 8) | p[1]);
}

uint32_t Registry::Load(std::string_view guest_path, uint32_t* handle) {
  *handle = 0;
  uint32_t call_entry = 0;
  uint32_t ldr = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const int i = Find(FileNameOf(guest_path));
    if (i < 0) {
      return kStatusNoSuchFile;
    }
    Layout& l = layouts_[size_t(i)];
    State& s = states_[size_t(i)];
    if (!s.image_loaded) {
      std::vector<uint8_t> xex;
      if (!host_.read_file(l.file, xex)) {
        return kStatusNoSuchFile;
      }
      std::vector<uint8_t> image;
      const XexImage info = LoadXex(xex.data(), xex.size(), image);
      if (!info.loaded || info.base != l.base || image.size() > l.size) {
        return kStatusNoSuchFile;  // not the module the registry was built from
      }
      if (!s.ldr) {
        s.ldr = MakeLoaderEntry(i);
        if (!s.ldr) {
          return kStatusNoMemory;
        }
      }
      std::memcpy(host_.memory() + l.base, image.data(), image.size());
      host_.bind_variables(info.imports);
      s.image_loaded = true;
      if (l.dll && l.entry_point) {
        call_entry = l.entry_point;
      }
    }
    uint8_t* count = host_.memory() + s.ldr + kLdrLoadCount;
    PutBe16(count, uint16_t(((count[0] << 8) | count[1]) + 1));
    ldr = s.ldr;
  }
  // DllMain outside the lock: it may itself ask for modules and procedures.
  if (call_entry) {
    host_.call(call_entry, ldr, 1 /* DLL_PROCESS_ATTACH */, 0);
  }
  *handle = ldr;
  return kStatusSuccess;
}

uint32_t Registry::Unload(uint32_t handle) {
  uint32_t call_entry = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const int i = FindHandle(handle);
    if (i < 0 || !states_[size_t(i)].image_loaded) {
      return kStatusInvalidHandle;
    }
    const Layout& l = layouts_[size_t(i)];
    if (l.executable) {
      return kStatusSuccess;  // the title's own executable stays
    }
    uint8_t* count = host_.memory() + handle + kLdrLoadCount;
    const uint16_t now = uint16_t(((count[0] << 8) | count[1]) - 1);
    PutBe16(count, now);
    if (now == 0 && l.dll && l.entry_point) {
      call_entry = l.entry_point;
    }
  }
  // DllMain(DLL_PROCESS_DETACH) while the module is still there: it may ask for its own
  // handle or procedures, as on the console. Outside the lock, as Load's attach.
  if (call_entry) {
    host_.call(call_entry, handle, 0 /* DLL_PROCESS_DETACH */, 0);
  }
  std::lock_guard<std::mutex> lock(mutex_);
  const int i = FindHandle(handle);
  if (i >= 0 && !layouts_[size_t(i)].executable && LoadCount(handle) == 0) {
    // Gone as far as the title can tell; its memory stays (nothing else is placed
    // there) and a later load reads the image afresh, as Xenia's does. A load during
    // the detach call raised the count again and keeps it.
    states_[size_t(i)].image_loaded = false;
  }
  return kStatusSuccess;
}

uint32_t Registry::GetHandle(std::string_view name, uint32_t* handle) const {
  std::lock_guard<std::mutex> lock(mutex_);
  *handle = 0;
  for (size_t i = 0; i < layouts_.size(); ++i) {
    const bool match = name.empty() ? layouts_[i].executable : layouts_[i].file == FileNameOf(name);
    if (match && states_[i].image_loaded) {
      *handle = states_[i].ldr;
      return kStatusSuccess;
    }
  }
  return kStatusNoSuchFile;
}

uint32_t Registry::GetProcedure(uint32_t handle, uint32_t ordinal, const char* name,
                                uint32_t* address) const {
  std::lock_guard<std::mutex> lock(mutex_);
  *address = 0;
  int i = -1;
  if (!handle) {
    for (size_t k = 0; k < layouts_.size(); ++k) {
      if (layouts_[k].executable) i = int(k);
    }
  } else {
    i = FindHandle(handle);
  }
  if (i < 0 || !states_[size_t(i)].image_loaded) {
    return kStatusInvalidHandle;
  }
  const Exports& e = layouts_[size_t(i)].exports;
  if (name) {
    auto it = e.by_name.find(name);
    if (it == e.by_name.end()) return kStatusEntrypointNotFound;
    *address = it->second;
  } else {
    auto it = e.by_ordinal.find(ordinal);
    if (it == e.by_ordinal.end()) return kStatusEntrypointNotFound;
    *address = it->second;
  }
  return kStatusSuccess;
}

}  // namespace warden::modules
