#ifndef TINYDBG_CORE_MEMORY_H_
#define TINYDBG_CORE_MEMORY_H_

#include <sys/types.h>

#include <cstddef>
#include <cstdint>

#include "error.h"

namespace tinydbg::memory {

// A single transfer is bounded to keep a malformed request from exhausting
// memory or blocking the debugger for an unbounded time.
constexpr std::size_t kMaxTransferBytes = 64U * 1024U * 1024U;

// Bulk target memory access.  Prefers process_vm_readv/writev and falls back
// to PTRACE_PEEKDATA/POKEDATA.  The tracee must be stopped by the caller.
//
// Read:  returns OK when at least one byte was read; *out_read < size means a
//        page fault stopped the transfer.  Returns kMemory when zero bytes
//        could be read.
// Write: returns OK only when all bytes were written; a partial write returns
//        kMemory with *out_written set.
Status Read(pid_t pid, std::uint64_t address, void* buffer, std::size_t size,
            std::size_t* out_read);

Status Write(pid_t pid, std::uint64_t address, const void* buffer, std::size_t size,
             std::size_t* out_written);

// Single-byte access via ptrace, used for software breakpoints.  This bypasses
// page write permissions (text is normally read-only) by using
// PTRACE_POKEDATA.
Status PeekByte(pid_t pid, std::uint64_t address, std::uint8_t* out);
Status PokeByte(pid_t pid, std::uint64_t address, std::uint8_t value);

}  // namespace tinydbg::memory

#endif  // TINYDBG_CORE_MEMORY_H_
