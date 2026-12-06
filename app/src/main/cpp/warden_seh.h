// Structured exception handling: the dispatcher's search, over the guest's own frames.
//
// DAI Assess 0.5.0 measured what Inquisition's handlers ask (docs/data/
// dai-step0-findings.md): 169 functions with a handler. 149 are __C_specific_handler's,
// with 162 scopes: 101 __finally, and 61 __except, every one with a filter function.
// 11 are the C++ compiler's, with no try blocks: destructors to run while unwinding, and
// no `catch` anywhere in the game. So an exception is caught, if at all, by one of 61
// __except scopes, after its filter says so.
//
// This finds, for a raise, which: it walks the guest stack (each frame's back chain at
// 0(r1), the return address into the caller saved at back chain - 8, as the Xbox 360
// compiler's prologues save it - kept only while XenonRecomp's skip_lr is off), finds
// each frame's function in its module's .pdata, and for a __C_specific_handler function
// tests its scopes in table order against the frame's address, as the handler does. The
// first __except scope covering it is where dispatch would call a filter; the __finally
// scopes passed on the way are what unwinding to it would run.
//
// The runtime does not dispatch yet - running the filter and resuming at its target needs
// the function map to make filters and targets callable (Phase 1). RtlRaiseException logs
// what this finds, so Phase 2's first boot names the scopes that matter.
//
// Pure: memory comes through a reader, images as bytes. Host-tested by tools/seh_host.cc.
#ifndef WARDEN_SEH_H_
#define WARDEN_SEH_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace warden::seh {

struct Scope {
  uint32_t begin = 0, end = 0;  // [begin, end): the guarded code
  uint32_t handler = 0;         // the filter, or the __finally block when target is 0
  uint32_t target = 0;          // where the __except block starts; 0 for a __finally
};

// A function .pdata flags as having a handler.
struct Function {
  uint32_t start = 0, end = 0;
  uint32_t handler = 0, data = 0;
  enum Kind { kCSpecific, kCxx, kOther } kind = kOther;
  std::vector<Scope> scopes;  // __C_specific_handler's, in table order
};

// One module's flagged functions, read from its loaded image.
class Table {
 public:
  // `image` is the module as loaded at `base` (PE headers first). `c_specific_thunks` are
  // the addresses of its __C_specific_handler import thunks (xboxkrnl.exe ordinal 0x1A5,
  // type 1 records). False, with *error, without .pdata.
  bool Read(const uint8_t* image, size_t size, uint32_t base,
            const std::vector<uint32_t>& c_specific_thunks, std::string* error);

  // The flagged function containing `pc`, or null.
  const Function* Find(uint32_t pc) const;
  uint32_t base() const { return base_; }
  uint32_t end() const { return end_; }
  const std::vector<Function>& functions() const { return functions_; }

 private:
  uint32_t base_ = 0, end_ = 0;
  std::vector<Function> functions_;  // by start
};

struct Frame {
  uint32_t pc = 0;  // the frame's address: the raise's call, or a call into the next frame
  uint32_t sp = 0;  // its r1: the establisher frame
  const Function* function = nullptr;  // when flagged
};

struct Search {
  std::vector<Frame> frames;  // from the raise outwards, as far as walked
  bool caught = false;        // an __except scope covers a frame
  size_t frame = 0;           // which
  Scope scope;                // the first covering __except scope there
  std::vector<std::pair<size_t, Scope>> finally;  // __finally scopes passed, by frame
  std::vector<size_t> cxx;    // frames of C++ functions passed (destructors to run)
  std::string ended;          // why the walk stopped without a catch
};

using Read32 = std::function<bool(uint32_t address, uint32_t* value)>;

// From a raise at `pc` with stack pointer `sp`: walks at most `max_frames` frames.
Search Find(const std::vector<const Table*>& modules, const Read32& read, uint32_t pc,
            uint32_t sp, size_t max_frames = 64);

// One line for a log.
std::string Describe(const Search& s);

}  // namespace warden::seh

#endif  // WARDEN_SEH_H_
