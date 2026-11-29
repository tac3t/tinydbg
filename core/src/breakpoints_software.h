#ifndef TINYDBG_CORE_BREAKPOINTS_SOFTWARE_H_
#define TINYDBG_CORE_BREAKPOINTS_SOFTWARE_H_

#include <sys/types.h>

#include <cstdint>
#include <vector>

#include "error.h"

namespace tinydbg {

// Mirrors TDBG_BREAKPOINT_SOFTWARE in the public header; abi.cpp asserts
// that they agree.
constexpr std::uint32_t kSoftwareBreakpointKind = 1;

struct SoftwareBreakpoint {
  std::uint64_t address = 0;
  std::uint8_t original_byte = 0;
  bool planted = false;  // 0xCC currently written at address
  std::uint32_t id = 0;
};

// Owns the software-breakpoint bookkeeping for one target.  The table patches
// and restores 0xCC bytes; the session owns the stop/step-over state machine.
class BreakpointTable {
 public:
  // Saves the original byte, writes 0xCC, and inserts the entry.  Duplicate
  // addresses are rejected.
  Status Insert(pid_t pid, std::uint64_t address, std::uint32_t* out_id);

  // Restores the original byte (if planted) and removes the entry.
  Status Remove(pid_t pid, std::uint64_t address);

  // Restores every planted breakpoint.  On a restore failure the entry is
  // kept so a later cleanup attempt can retry; the first error is returned.
  Status RestoreAll(pid_t pid);

  // Used when a breakpoint is hit: put the original byte back and mark the
  // entry as not planted.  The session then single-steps over it.
  Status RestoreForStep(pid_t pid, std::uint64_t address);

  // Writes 0xCC again after a step-over.
  Status Replant(pid_t pid, std::uint64_t address);

  SoftwareBreakpoint* Find(std::uint64_t address);
  const SoftwareBreakpoint* Find(std::uint64_t address) const;
  bool Contains(std::uint64_t address) const;

  const std::vector<SoftwareBreakpoint>& entries() const { return entries_; }

  // Drops bookkeeping without touching target memory.  Used after exit/exec,
  // where the old address space no longer exists.
  void Clear();

 private:
  std::vector<SoftwareBreakpoint> entries_;
  std::uint32_t next_id_ = 1;
};

}  // namespace tinydbg

#endif  // TINYDBG_CORE_BREAKPOINTS_SOFTWARE_H_
