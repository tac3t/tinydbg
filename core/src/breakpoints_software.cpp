#include "breakpoints_software.h"

#include <algorithm>
#include <utility>

#include "memory.h"

namespace tinydbg {
namespace {
constexpr std::uint8_t kInt3 = 0xCC;
}  // namespace

Status BreakpointTable::Insert(pid_t pid, std::uint64_t address, std::uint32_t* out_id) {
  if (Find(address) != nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "a breakpoint already exists at " + HexAddress(address));
  }

  // Reserve before patching the target so a later allocation failure cannot
  // leave a 0xCC byte without bookkeeping.
  entries_.reserve(entries_.size() + 1);

  std::uint8_t original = 0;
  Status read_status = memory::PeekByte(pid, address, &original);
  if (!read_status.ok()) {
    return read_status;
  }
  if (original == kInt3) {
    // Stepping over a software breakpoint executes the original instruction.
    // If that instruction is itself int3, the step immediately re-enters the
    // breakpoint and the debugger would loop.  Reject the address explicitly.
    return Status::Error(ErrorCode::kInvalidArgument,
                         "address " + HexAddress(address) +
                             " already contains 0xCC (int3); a software breakpoint cannot be "
                             "placed on an int3 instruction");
  }
  Status write_status = memory::PokeByte(pid, address, kInt3);
  if (!write_status.ok()) {
    return write_status;
  }

  std::uint32_t id = next_id_++;
  if (next_id_ == 0) {
    next_id_ = 1;
  }
  entries_.push_back(SoftwareBreakpoint{address, original, true, id});
  if (out_id != nullptr) {
    *out_id = id;
  }
  return Status::Ok();
}

Status BreakpointTable::Remove(pid_t pid, std::uint64_t address) {
  auto it =
      std::find_if(entries_.begin(), entries_.end(),
                   [address](const SoftwareBreakpoint& entry) { return entry.address == address; });
  if (it == entries_.end()) {
    return Status::Error(ErrorCode::kNotFound, "no breakpoint at " + HexAddress(address));
  }
  if (it->planted) {
    Status restore = memory::PokeByte(pid, address, it->original_byte);
    if (!restore.ok()) {
      return restore;
    }
  }
  entries_.erase(it);
  return Status::Ok();
}

Status BreakpointTable::RestoreAll(pid_t pid) {
  Status first_error = Status::Ok();
  for (SoftwareBreakpoint& entry : entries_) {
    if (!entry.planted) {
      continue;
    }
    Status restore = memory::PokeByte(pid, entry.address, entry.original_byte);
    if (restore.ok()) {
      entry.planted = false;
    } else if (first_error.ok()) {
      first_error = std::move(restore);
    }
  }
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                [](const SoftwareBreakpoint& entry) { return !entry.planted; }),
                 entries_.end());
  return first_error;
}

Status BreakpointTable::RestoreForStep(pid_t pid, std::uint64_t address) {
  SoftwareBreakpoint* entry = Find(address);
  if (entry == nullptr) {
    return Status::Error(ErrorCode::kNotFound, "no breakpoint at " + HexAddress(address));
  }
  if (!entry->planted) {
    return Status::Ok();
  }
  Status restore = memory::PokeByte(pid, address, entry->original_byte);
  if (!restore.ok()) {
    return restore;
  }
  entry->planted = false;
  return Status::Ok();
}

Status BreakpointTable::Replant(pid_t pid, std::uint64_t address) {
  SoftwareBreakpoint* entry = Find(address);
  if (entry == nullptr) {
    return Status::Error(ErrorCode::kNotFound, "no breakpoint at " + HexAddress(address));
  }
  if (entry->planted) {
    return Status::Ok();
  }
  Status write_status = memory::PokeByte(pid, address, kInt3);
  if (!write_status.ok()) {
    return write_status;
  }
  entry->planted = true;
  return Status::Ok();
}

SoftwareBreakpoint* BreakpointTable::Find(std::uint64_t address) {
  auto it =
      std::find_if(entries_.begin(), entries_.end(),
                   [address](const SoftwareBreakpoint& entry) { return entry.address == address; });
  return it == entries_.end() ? nullptr : &*it;
}

const SoftwareBreakpoint* BreakpointTable::Find(std::uint64_t address) const {
  auto it =
      std::find_if(entries_.begin(), entries_.end(),
                   [address](const SoftwareBreakpoint& entry) { return entry.address == address; });
  return it == entries_.end() ? nullptr : &*it;
}

bool BreakpointTable::Contains(std::uint64_t address) const { return Find(address) != nullptr; }

void BreakpointTable::Clear() { entries_.clear(); }

}  // namespace tinydbg
