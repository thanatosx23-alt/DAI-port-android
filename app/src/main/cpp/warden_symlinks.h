// The kernel's symbolic links: ObCreateSymbolicLink and ObDeleteSymbolicLink (missing from
// the inherited runtime, imported by Inquisition). A title links a name of its own ("cache:"
// or "\??\cache:") to a device path, then opens files through the name; warden_fs.cc's
// ParseGuestPath resolves a path through this table before it looks for a device. Glue in
// warden_imports_io.cc. Host-tested by tools/symlinks_host.cc (test_symbolic_links).
//
// As Xenia (xboxkrnl_ob.cc, its file system's RegisterSymbolicLink): names and targets are
// canonical guest paths - '/' read as '\', repeated separators and a trailing one dropped,
// "." and ".." resolved - with a leading "\??\" stripped from the name. Names compare without
// case. A path is resolved through the longest name that is all of it or is followed by a
// separator; a target may itself be a link, followed up to kMaxDepth times (a cycle stops
// there, resolved as far as it got).
//
// Pure; not thread-safe: the glue's lock covers it.
#ifndef WARDEN_SYMLINKS_H_
#define WARDEN_SYMLINKS_H_

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace warden::symlinks {

constexpr int kMaxDepth = 8;

// The canonical form of a guest path, as above; nullopt for a ".." that climbs above the
// path's first component (the device), which names nothing.
std::optional<std::string> Canonical(std::string_view path);

class Table {
 public:
  // False when either path is empty, only a separator, or not canonicalizable. A name
  // already linked is relinked.
  bool Add(std::string_view name, std::string_view target);
  // False when the name is not linked.
  bool Remove(std::string_view name);
  // The path with its link name replaced by the target; the path unchanged (still
  // canonical) when no link covers it; nullopt when it is not canonicalizable.
  std::optional<std::string> Resolve(std::string_view path) const;
  size_t size() const { return links_.size(); }

 private:
  // lower-case canonical name -> canonical target
  std::map<std::string, std::string> links_;
};

}  // namespace warden::symlinks

#endif  // WARDEN_SYMLINKS_H_
