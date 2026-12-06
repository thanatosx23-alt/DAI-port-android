// Structured exception handling: the dispatcher's search. See warden_seh.h.

#include "warden_seh.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace warden::seh {

namespace {

constexpr uint32_t kCxxMagic0 = 0x19930520, kCxxMagic2 = 0x19930522;
constexpr uint32_t kMaxScopes = 0x400;

uint32_t Be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
uint32_t Le32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
uint16_t Le16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }

bool Inside(uint64_t offset, uint64_t length, uint64_t size) {
  return offset <= size && length <= size - offset;
}

std::string Hex(uint32_t v) {
  char text[12];
  std::snprintf(text, sizeof(text), "%08X", v);
  return text;
}

}  // namespace

bool Table::Read(const uint8_t* image, size_t size, uint32_t base,
                 const std::vector<uint32_t>& c_specific_thunks, std::string* error) {
  functions_.clear();
  base_ = base;
  end_ = uint32_t(std::min<uint64_t>(uint64_t(base) + size, 0xFFFFFFFFu));
  if (size < 0x40 || image[0] != 'M' || image[1] != 'Z') {
    *error = "no PE headers";
    return false;
  }
  const uint32_t pe = Le32(image + 0x3C);
  if (!Inside(pe, 24, size) || std::memcmp(image + pe, "PE\0\0", 4) != 0) {
    *error = "no PE header";
    return false;
  }
  const uint16_t count = Le16(image + pe + 6);
  const uint64_t headers = uint64_t(pe) + 24 + Le16(image + pe + 20);
  uint64_t pdata = 0, pdata_size = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint64_t h = headers + 40ull * i;
    if (!Inside(h, 40, size)) {
      *error = "section headers run past the image";
      return false;
    }
    if (std::memcmp(image + h, ".pdata\0", 7) == 0) {
      pdata_size = Le32(image + h + 8);
      pdata = Le32(image + h + 12);
    }
  }
  if (!pdata || !Inside(pdata, pdata_size, size)) {
    *error = "no .pdata in the image";
    return false;
  }
  auto word = [&](uint32_t address, uint32_t* out) {
    const uint64_t off = uint64_t(address) - base;
    if (address < base || !Inside(off, 4, size)) return false;
    *out = Be32(image + off);
    return true;
  };
  for (uint64_t at = pdata; at + 8 <= pdata + pdata_size; at += 8) {
    const uint32_t start = Be32(image + at), bits = Be32(image + at + 4);
    if (!(bits & 0x80000000u)) {
      continue;
    }
    Function f;
    f.start = start;
    f.end = start + ((bits >> 8) & 0x3FFFFF) * 4;
    if (!word(start - 8, &f.handler) || !word(start - 4, &f.data)) {
      continue;  // no record before it: nothing a dispatcher could use
    }
    const bool c_specific = std::find(c_specific_thunks.begin(), c_specific_thunks.end(),
                                      f.handler) != c_specific_thunks.end();
    uint32_t first = 0;
    if (c_specific) {
      uint32_t n = 0;
      if (!word(f.data, &n) || n > kMaxScopes) {
        continue;  // not a scope table
      }
      bool whole = true;
      for (uint32_t k = 0; k < n && whole; ++k) {
        Scope s;
        const uint32_t e = f.data + 4 + 16 * k;
        whole = word(e, &s.begin) && word(e + 4, &s.end) && word(e + 8, &s.handler) &&
                word(e + 12, &s.target);
        f.scopes.push_back(s);
      }
      if (!whole) {
        continue;
      }
      f.kind = Function::kCSpecific;
    } else if (word(f.data, &first) && first >= kCxxMagic0 && first <= kCxxMagic2) {
      f.kind = Function::kCxx;
    }
    functions_.push_back(std::move(f));
  }
  std::sort(functions_.begin(), functions_.end(),
            [](const Function& a, const Function& b) { return a.start < b.start; });
  functions_.erase(std::unique(functions_.begin(), functions_.end(),
                               [](const Function& a, const Function& b) { return a.start == b.start; }),
                   functions_.end());
  return true;
}

const Function* Table::Find(uint32_t pc) const {
  auto it = std::upper_bound(functions_.begin(), functions_.end(), pc,
                             [](uint32_t value, const Function& f) { return value < f.start; });
  if (it == functions_.begin()) {
    return nullptr;
  }
  --it;
  return pc < it->end ? &*it : nullptr;
}

Search Find(const std::vector<const Table*>& modules, const Read32& read, uint32_t pc,
            uint32_t sp, size_t max_frames) {
  Search s;
  while (s.frames.size() < max_frames) {
    Frame frame;
    frame.pc = pc;
    frame.sp = sp;
    for (const Table* t : modules) {
      if (pc >= t->base() && pc < t->end()) {
        frame.function = t->Find(pc);
        break;
      }
    }
    s.frames.push_back(frame);
    const size_t index = s.frames.size() - 1;
    if (const Function* f = frame.function) {
      if (f->kind == Function::kCxx) {
        s.cxx.push_back(index);
      }
      // __C_specific_handler's order: the table's, the first covering scope deciding.
      for (const Scope& scope : f->scopes) {
        if (pc < scope.begin || pc >= scope.end) {
          continue;
        }
        if (scope.target == 0) {
          s.finally.emplace_back(index, scope);
          continue;
        }
        s.caught = true;
        s.frame = index;
        s.scope = scope;
        return s;
      }
    }
    // The caller: the back chain, and the return address saved below it.
    uint32_t back = 0, ret = 0;
    if (!read(sp, &back) || back == 0) {
      s.ended = "the stack's back chain ends";
      return s;
    }
    if (back <= sp) {
      s.ended = "the back chain does not go up the stack (" + Hex(back) + ")";
      return s;
    }
    if (!read(back - 8, &ret) || ret < 4) {
      s.ended = "no return address saved below " + Hex(back);
      return s;
    }
    pc = ret - 4;  // the call
    sp = back;
  }
  s.ended = "more than " + std::to_string(max_frames) + " frames";
  return s;
}

std::string Describe(const Search& s) {
  std::string text = std::to_string(s.frames.size()) + " frames";
  if (s.caught) {
    const Frame& f = s.frames[s.frame];
    text += "; caught in frame " + std::to_string(s.frame) + ", function " +
            Hex(f.function->start) + " at " + Hex(f.pc) + ": __except [" + Hex(s.scope.begin) +
            "-" + Hex(s.scope.end) + ") filter " + Hex(s.scope.handler) + " -> " +
            Hex(s.scope.target) + ", establisher " + Hex(f.sp);
  } else {
    text += "; not caught: " + s.ended;
  }
  for (const auto& [frame, scope] : s.finally) {
    text += "; __finally " + Hex(scope.handler) + " in frame " + std::to_string(frame);
  }
  for (size_t frame : s.cxx) {
    text += "; C++ destructors in frame " + std::to_string(frame);
  }
  return text;
}

}  // namespace warden::seh
