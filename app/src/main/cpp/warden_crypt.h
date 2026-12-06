// XeCryptSha (xboxkrnl), missing from the inherited runtime and imported by Inquisition:
// SHA-1 over up to three buffers in turn, the first `output_size` bytes of the digest (at
// most 20) written out. Bound by warden_imports_crypt.cc; host-tested by
// tools/crypt_host.cc (test_xecrypt_sha) against Python's hashlib.
#ifndef WARDEN_CRYPT_H_
#define WARDEN_CRYPT_H_

#include <cstdint>

namespace warden::crypt {

struct Span {
  const uint8_t* data;  // may be null when size is 0
  uint32_t size;
};

// Writes min(output_size, 20) bytes of SHA-1(a || b || c) to `output`.
void Sha(Span a, Span b, Span c, uint8_t* output, uint32_t output_size);

}  // namespace warden::crypt

#endif  // WARDEN_CRYPT_H_
