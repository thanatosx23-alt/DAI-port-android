// XeCryptSha. See warden_crypt.h.

#include "warden_crypt.h"

#include <algorithm>
#include <cstring>

#include <TinySHA1.hpp>

namespace warden::crypt {

void Sha(Span a, Span b, Span c, uint8_t* output, uint32_t output_size) {
  sha1::SHA1 sha;
  for (const Span& s : {a, b, c}) {
    if (s.data && s.size) {
      sha.processBytes(s.data, s.size);
    }
  }
  uint8_t digest[20];
  sha.finalize(digest);
  if (output) {
    std::memcpy(output, digest, std::min<uint32_t>(output_size, sizeof(digest)));
  }
}

}  // namespace warden::crypt
