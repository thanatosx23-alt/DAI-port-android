// The hard-drive path of a content package, as XamContentResolve hands it to the title and
// as the title then opens it: Xenia's layout (content_manager.cc, ResolveHddContentPath),
//
//   \Device\Harddisk0\Partition1\Content\<XUID, 16 hex>\<title, 8 hex>\<type, 8 hex>\<name>
//
// with the XUID only for saved games (type 1) and zeros otherwise. The runtime keeps a
// content type's packages in files/content/<type, 8 hex>/<name> (warden_xam.cc,
// warden_dlc.cc), so a parsed path is the type, the package's name and the rest below it;
// the XUID and title are checked for form only (one title, one user).
//
// Pure; host-tested by tools/content_path_host.cc (test_content_paths).
#ifndef WARDEN_CONTENT_PATH_H_
#define WARDEN_CONTENT_PATH_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace warden::content_path {

constexpr std::string_view kHddContent = "\\Device\\Harddisk0\\Partition1\\Content";

std::string HddPath(uint64_t xuid, uint32_t title, uint32_t type, std::string_view name);

struct HddLocation {
  uint32_t type = 0;
  std::string name;                // empty: the type's folder itself
  std::vector<std::string> rest;   // components below the package
};

// A path under kHddContent (case-insensitive, either separator; a device path, so never
// behind \??\, which holds drive letters), or nullopt. Stops at the levels it has: "...\Content\<xuid>\<title>\<type>" names the
// type's folder; anything shallower, a field that is not hex of its length, or a "." or
// ".." component is nullopt.
std::optional<HddLocation> ParseHdd(std::string_view path);

// A content package's name as XCONTENT_DATA carries it (42 bytes, NUL-padded), if it is
// one a folder can have: 1 to 42 printable characters, none of \ / : * ? " < > |, and
// not "." or "..".
std::optional<std::string> PackageName(const uint8_t* bytes42);

}  // namespace warden::content_path

#endif  // WARDEN_CONTENT_PATH_H_
