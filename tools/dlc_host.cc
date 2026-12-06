// Host harness for the package installer (app/src/main/cpp/warden_dlc.cc), run by
// tools/dai/test_dai_tools.py on synthetic discs and packages:
//
//   dlc_host <package or disc image> <content folder> <title ID, hex>
//
// prints what Install says, then the progress it reports.

#include <fcntl.h>

#include <cinttypes>
#include <cstdio>
#include <cstdlib>

#include "warden_dlc.h"

int main(int argc, char** argv) {
  if (argc != 4) {
    std::fprintf(stderr, "usage: dlc_host <file> <content folder> <title ID>\n");
    return 2;
  }
  const int fd = open(argv[1], O_RDONLY);
  const uint32_t title = uint32_t(std::strtoul(argv[3], nullptr, 16));
  std::printf("%s\n", warden::dlc::Install(fd, argv[2], "", title).c_str());
  uint64_t done = 0, total = 0;
  warden::dlc::Progress(done, total);
  std::printf("progress %" PRIu64 "/%" PRIu64 "\n", done, total);
  return 0;
}
