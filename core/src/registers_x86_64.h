#ifndef TINYDBG_CORE_REGISTERS_X86_64_H_
#define TINYDBG_CORE_REGISTERS_X86_64_H_

#include <sys/types.h>
#include <sys/user.h>

#include <cstdint>

#include "error.h"

namespace tinydbg {

struct Registers {
  std::uint64_t rax = 0;
  std::uint64_t rbx = 0;
  std::uint64_t rcx = 0;
  std::uint64_t rdx = 0;
  std::uint64_t rsi = 0;
  std::uint64_t rdi = 0;
  std::uint64_t rbp = 0;
  std::uint64_t rsp = 0;
  std::uint64_t r8 = 0;
  std::uint64_t r9 = 0;
  std::uint64_t r10 = 0;
  std::uint64_t r11 = 0;
  std::uint64_t r12 = 0;
  std::uint64_t r13 = 0;
  std::uint64_t r14 = 0;
  std::uint64_t r15 = 0;
  std::uint64_t rip = 0;
  std::uint64_t rflags = 0;
  std::uint64_t cs = 0;
  std::uint64_t ss = 0;
  std::uint64_t ds = 0;
  std::uint64_t es = 0;
  std::uint64_t fs = 0;
  std::uint64_t gs = 0;
  std::uint64_t fs_base = 0;
  std::uint64_t gs_base = 0;
};

// PTRACE_GETREGS / PTRACE_SETREGS wrappers for the core's internal use.
Status ReadRawRegisters(pid_t pid, user_regs_struct* out);
Status WriteRawRegisters(pid_t pid, const user_regs_struct& regs);

Status ReadRegisters(pid_t pid, Registers* out);

// Rewinds RIP after an int3 stop (rip - 1).
Status SetInstructionPointer(pid_t pid, std::uint64_t rip);

}  // namespace tinydbg

#endif  // TINYDBG_CORE_REGISTERS_X86_64_H_
