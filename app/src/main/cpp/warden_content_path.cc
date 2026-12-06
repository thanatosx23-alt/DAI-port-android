// Content package paths. See warden_content_path.h.

#include "warden_content_path.h"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace warden::content_path {

namespace {

bool IsSeparator(char c) { return c == '\\' || c == '/'; }

std::optional<uint64_t> HexField(const std::string& s, size_t digits) {
  if (s.size() != digits) return std::nullopt;
  uint64_t v = 0;
  for (char c : s) {
    if (!std::isxdigit(uint8_t(c))) return std::nullopt;
    v = v * 16 + uint64_t(std::isdigit(uint8_t(c)) ? c - '0' : std::tolower(uint8_t(c)) - 'a' + 10);
  }
  return v;
}

}  // namespace

std::string HddPath(uint64_t xuid, uint32_t title, uint32_t type, std::string_view name) {
  char fields[48];
  std::snprintf(fields, sizeof(fields), "\\%016llX\\%08X\\%08X\\",
                (unsigned long long)(type == 1 ? xuid : 0), title, type);
  return std::string(kHddContent) + fields + std::string(name);
}

std::optional<HddLocation> ParseHdd(std::string_view path) {
  // The prefix, compared with either separator.
  if (path.size() < kHddContent.size()) return std::nullopt;
  for (size_t i = 0; i < kHddContent.size(); ++i) {
    const char a = path[i], b = kHddContent[i];
    if (IsSeparator(b) ? !IsSeparator(a) : std::tolower(uint8_t(a)) != std::tolower(uint8_t(b))) {
      return std::nullopt;
    }
  }
  path.remove_prefix(kHddContent.size());
  if (!path.empty() && !IsSeparator(path[0])) return std::nullopt;  // "...\Contents"
  std::vector<std::string> parts;
  std::string part;
  for (size_t i = 0; i <= path.size(); ++i) {
    if (i == path.size() || IsSeparator(path[i])) {
      if (!part.empty()) {
        if (part == "." || part == "..") return std::nullopt;
        parts.push_back(part);
      }
      part.clear();
    } else {
      part.push_back(path[i]);
    }
  }
  if (parts.size() < 3 || !HexField(parts[0], 16) || !HexField(parts[1], 8)) {
    return std::nullopt;
  }
  const auto type = HexField(parts[2], 8);
  if (!type) return std::nullopt;
  HddLocation location;
  location.type = uint32_t(*type);
  if (parts.size() > 3) location.name = parts[3];
  for (size_t i = 4; i < parts.size(); ++i) location.rest.push_back(parts[i]);
  return location;
}

std::optional<std::string> PackageName(const uint8_t* bytes42) {
  std::string name;
  for (size_t i = 0; i < 42 && bytes42[i]; ++i) {
    const char c = char(bytes42[i]);
    if (uint8_t(c) < 0x20 || uint8_t(c) >= 0x7F || std::strchr("\\/:*?\"<>|", c)) {
      return std::nullopt;
    }
    name.push_back(c);
  }
  if (name.empty() || name == "." || name == "..") return std::nullopt;
  return name;
}

}  // namespace warden::content_path
