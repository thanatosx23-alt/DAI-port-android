// The kernel's symbolic links. See warden_symlinks.h.

#include "warden_symlinks.h"

#include <cctype>
#include <vector>

namespace warden::symlinks {

namespace {

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

bool IsSeparator(char c) { return c == '\\' || c == '/'; }

bool StartsWithNoCase(std::string_view text, std::string_view prefix) {
  if (text.size() < prefix.size()) {
    return false;
  }
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(text[i])) !=
        std::tolower(static_cast<unsigned char>(prefix[i]))) {
      return false;
    }
  }
  return true;
}

}  // namespace

std::optional<std::string> Canonical(std::string_view path) {
  if (path.size() >= 4 && IsSeparator(path[0]) && path[1] == '?' && path[2] == '?' &&
      IsSeparator(path[3])) {
    path.remove_prefix(4);
  }
  const bool rooted = !path.empty() && IsSeparator(path.front());
  std::vector<std::string_view> parts;
  size_t start = 0;
  while (start < path.size()) {
    size_t end = start;
    while (end < path.size() && !IsSeparator(path[end])) {
      ++end;
    }
    const std::string_view part = path.substr(start, end - start);
    if (part == "..") {
      if (parts.size() <= 1) {
        return std::nullopt;
      }
      parts.pop_back();
    } else if (!part.empty() && part != ".") {
      parts.push_back(part);
    }
    start = end + 1;
  }
  std::string out = rooted ? "\\" : "";
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i) {
      out += '\\';
    }
    out += parts[i];
  }
  return out;
}

bool Table::Add(std::string_view name, std::string_view target) {
  const auto n = Canonical(name);
  const auto t = Canonical(target);
  if (!n || !t || n->empty() || *n == "\\" || t->empty() || *t == "\\") {
    return false;
  }
  links_[Lower(*n)] = *t;
  return true;
}

bool Table::Remove(std::string_view name) {
  const auto n = Canonical(name);
  return n && links_.erase(Lower(*n)) != 0;
}

std::optional<std::string> Table::Resolve(std::string_view path) const {
  auto current = Canonical(path);
  if (!current) {
    return std::nullopt;
  }
  for (int depth = 0; depth < kMaxDepth; ++depth) {
    const std::string* best_target = nullptr;
    size_t best_length = 0;
    // Of the names covering the path, each shorter one is a prefix of the longer, so the
    // map's order would find the longest last; the length is compared all the same.
    for (const auto& [name, target] : links_) {
      if (name.size() > best_length && StartsWithNoCase(*current, name) &&
          (current->size() == name.size() || (*current)[name.size()] == '\\')) {
        best_target = &target;
        best_length = name.size();
      }
    }
    if (!best_target) {
      break;
    }
    // Canonical as it stands: the target is, and the rest is a canonical path's tail.
    current = *best_target + current->substr(best_length);
  }
  return current;
}

}  // namespace warden::symlinks
