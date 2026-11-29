#include "registers_x86_64.h"

#include "tracer_linux.h"

namespace tinydbg {

Status ReadRawRegisters(pid_t pid, user_regs_struct* out) { return tracer::GetRegs(pid, out); }

Status WriteRawRegisters(pid_t pid, const user_regs_struct& regs) {
  return tracer::SetRegs(pid, regs);
}

Status ReadRegisters(pid_t pid, Registers* out) {
  if (out == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "out must not be NULL");
  }
  user_regs_struct raw{};
  Status status = ReadRawRegisters(pid, &raw);
  if (!status.ok()) {
    return status;
  }
  out->rax = raw.rax;
  out->rbx = raw.rbx;
  out->rcx = raw.rcx;
  out->rdx = raw.rdx;
  out->rsi = raw.rsi;
  out->rdi = raw.rdi;
  out->rbp = raw.rbp;
  out->rsp = raw.rsp;
  out->r8 = raw.r8;
  out->r9 = raw.r9;
  out->r10 = raw.r10;
  out->r11 = raw.r11;
  out->r12 = raw.r12;
  out->r13 = raw.r13;
  out->r14 = raw.r14;
  out->r15 = raw.r15;
  out->rip = raw.rip;
  out->rflags = raw.eflags;
  out->cs = raw.cs;
  out->ss = raw.ss;
  out->ds = raw.ds;
  out->es = raw.es;
  out->fs = raw.fs;
  out->gs = raw.gs;
  out->fs_base = raw.fs_base;
  out->gs_base = raw.gs_base;
  return Status::Ok();
}

Status SetInstructionPointer(pid_t pid, std::uint64_t rip) {
  user_regs_struct raw{};
  Status status = ReadRawRegisters(pid, &raw);
  if (!status.ok()) {
    return status;
  }
  raw.rip = rip;
  return WriteRawRegisters(pid, raw);
}

}  // namespace tinydbg
