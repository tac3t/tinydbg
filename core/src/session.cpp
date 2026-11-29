#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "session.h"

#include <sys/ptrace.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <string>
#include <utility>

#include "address.h"
#include "memory.h"
#include "tracer_linux.h"

namespace tinydbg {
namespace {

class SpawnedChildGuard {
 public:
  explicit SpawnedChildGuard(pid_t pid) : pid_(pid) {}
  ~SpawnedChildGuard() {
    if (armed_) {
      tracer::KillAndReap(pid_);
    }
  }

  SpawnedChildGuard(const SpawnedChildGuard&) = delete;
  SpawnedChildGuard& operator=(const SpawnedChildGuard&) = delete;

  void Release() noexcept { armed_ = false; }

 private:
  pid_t pid_ = 0;
  bool armed_ = true;
};

class AttachedTraceeGuard {
 public:
  explicit AttachedTraceeGuard(pid_t pid) : pid_(pid) {}
  ~AttachedTraceeGuard() noexcept {
    if (!armed_) {
      return;
    }
    try {
      bool gone = false;
      Status detach = tracer::Detach(pid_, 0, &gone);
      if (!detach.ok() && !gone) {
        tracer::KillAndReap(pid_);
      }
    } catch (...) {
      // Last-resort: try to kill rather than leaving a stopped tracee.
      tracer::KillAndReap(pid_);
    }
  }

  AttachedTraceeGuard(const AttachedTraceeGuard&) = delete;
  AttachedTraceeGuard& operator=(const AttachedTraceeGuard&) = delete;

  void Release() noexcept { armed_ = false; }

 private:
  pid_t pid_ = 0;
  bool armed_ = true;
};

const char* StateName(State state) {
  switch (state) {
    case State::kCreated:
      return "created";
    case State::kStopped:
      return "stopped";
    case State::kRunning:
      return "running";
    case State::kExited:
      return "exited";
    case State::kDetached:
      return "detached";
    case State::kError:
      return "error";
  }
  return "unknown";
}

std::uint32_t PtraceEventOf(int status) { return static_cast<std::uint32_t>(status) >> 16U; }

}  // namespace

Result<std::unique_ptr<Session>> Session::Create() {
  return Result<std::unique_ptr<Session>>::Ok(std::make_unique<Session>());
}

Session::Session() : owner_thread_(std::this_thread::get_id()) {}

Session::~Session() { Destroy(); }

bool Session::CheckThread() const { return owner_thread_ == std::this_thread::get_id(); }

Status Session::RequireState(State expected, const char* operation) const {
  if (state_ == expected) {
    return Status::Ok();
  }
  return Status::Error(ErrorCode::kInvalidState,
                       std::string(operation) + " requires the session to be " +
                           StateName(expected) + "; it is currently " + StateName(state_) + ".");
}

Status Session::RequireStopped(const char* operation) const {
  return RequireState(State::kStopped, operation);
}

void Session::ClearTargetState() {
  breakpoints_.Clear();
  step_over_bp_.reset();
  symbols_.Invalidate();
  maps_.clear();
  maps_dirty_ = true;
  pending_signal_ = 0;
  unknown_stop_ = false;
  unsafe_to_detach_ = false;
  wait_phase_ = WaitPhase::kVisible;
}

bool Session::HasPlantedBreakpoints() const {
  for (const SoftwareBreakpoint& entry : breakpoints_.entries()) {
    if (entry.planted) {
      return true;
    }
  }
  return false;
}

Status Session::Spawn(const std::string& program, const std::vector<std::string>& argv) {
  Status state = RequireState(State::kCreated, "spawn");
  if (!state.ok()) {
    return state;
  }
  if (program.empty() || argv.empty()) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "spawn requires a program and a non-empty argv");
  }

  pid_t child = 0;
  Status spawn = tracer::Spawn(program, argv, &child);
  if (!spawn.ok()) {
    return spawn;
  }
  SpawnedChildGuard child_guard(child);
  Status architecture = CheckTargetArchitecture(child);
  if (!architecture.ok()) {
    return architecture;
  }

  pid_ = child;
  attached_ = false;
  spawned_ = true;
  has_tracee_ = true;
  tracee_stopped_ = true;
  state_ = State::kStopped;
  // Ownership has moved into the session; the guard must not reap it.
  child_guard.Release();
  ClearTargetState();
  return Status::Ok();
}

Status Session::Attach(std::int32_t pid) {
  Status state = RequireState(State::kCreated, "attach");
  if (!state.ok()) {
    return state;
  }
  if (pid <= 0) {
    return Status::Error(ErrorCode::kInvalidArgument, "pid must be a positive integer");
  }
  if (pid == static_cast<std::int32_t>(::getpid())) {
    return Status::Error(ErrorCode::kInvalidArgument, "cannot attach tinydbg to itself");
  }

  Status attach = tracer::Attach(static_cast<pid_t>(pid));
  if (!attach.ok()) {
    return attach;
  }
  AttachedTraceeGuard attach_guard(static_cast<pid_t>(pid));
  Status architecture = CheckTargetArchitecture(static_cast<pid_t>(pid));
  if (!architecture.ok()) {
    return architecture;
  }

  pid_ = static_cast<pid_t>(pid);
  attached_ = true;
  spawned_ = false;
  has_tracee_ = true;
  tracee_stopped_ = true;
  state_ = State::kStopped;
  attach_guard.Release();
  ClearTargetState();
  return Status::Ok();
}

Status Session::ResumeExecution(int signal, bool single_step, WaitPhase phase) {
  bool gone = false;
  Status status = tracer::Resume(pid_, signal, single_step, &gone);
  if (!status.ok()) {
    // PTRACE_CONT/SINGLESTEP failed without ESRCH; the tracee is still
    // stopped as far as we can tell.  Leave state alone so the caller can
    // retry or destroy the session.
    tracee_stopped_ = true;
    return status;
  }
  pending_signal_ = 0;
  wait_phase_ = phase;
  state_ = State::kRunning;
  tracee_stopped_ = false;
  return Status::Ok();
}

Status Session::Continue() {
  Status state = RequireStopped("continue");
  if (!state.ok()) {
    return state;
  }
  if (unknown_stop_) {
    return Status::Error(ErrorCode::kInvalidState,
                         "cannot continue after an unrecognized stop; detach or quit");
  }
  const bool step_over = step_over_bp_.has_value();
  return ResumeExecution(pending_signal_, step_over,
                         step_over ? WaitPhase::kStepOverForContinue : WaitPhase::kVisible);
}

Status Session::Step() {
  Status state = RequireStopped("step");
  if (!state.ok()) {
    return state;
  }
  if (unknown_stop_) {
    return Status::Error(ErrorCode::kInvalidState,
                         "cannot step after an unrecognized stop; detach or quit");
  }

  if (step_over_bp_) {
    return ResumeExecution(pending_signal_, true, WaitPhase::kStepOverForStep);
  }

  user_regs_struct raw{};
  Status regs_status = ReadRawRegisters(pid_, &raw);
  if (!regs_status.ok()) {
    state_ = State::kError;
    return regs_status;
  }
  const SoftwareBreakpoint* current = breakpoints_.Find(raw.rip);
  if (current != nullptr && current->planted) {
    Status restore = breakpoints_.RestoreForStep(pid_, raw.rip);
    if (!restore.ok()) {
      state_ = State::kError;
      return restore;
    }
    step_over_bp_ = raw.rip;
    return ResumeExecution(pending_signal_, true, WaitPhase::kStepOverForStep);
  }
  return ResumeExecution(pending_signal_, true, WaitPhase::kVisible);
}

Status Session::ReplantStepOver() {
  if (!step_over_bp_) {
    return Status::Ok();
  }
  const std::uint64_t address = *step_over_bp_;
  Status status = breakpoints_.Replant(pid_, address);
  if (!status.ok()) {
    state_ = State::kError;
    return status;
  }
  step_over_bp_.reset();
  return Status::Ok();
}

void Session::FillEventBase(Event* out_event, int status) const {
  out_event->pid = static_cast<std::int32_t>(pid_);
  out_event->tid = static_cast<std::int32_t>(pid_);
  out_event->raw_status = status;
}

void Session::FillSigInfo(Event* out_event, const siginfo_t& info, bool have_info) const {
  if (!have_info) {
    return;
  }
  out_event->siginfo_code = info.si_code;
  out_event->siginfo_addr = reinterpret_cast<std::uintptr_t>(info.si_addr);
  out_event->siginfo_pid = info.si_pid;
  out_event->siginfo_uid = info.si_uid;
}

Status Session::HandleBreakpointHit(int status, user_regs_struct regs, const siginfo_t& info,
                                    bool have_info, Event* out_event) {
  if (regs.rip == 0) {
    unsafe_to_detach_ = true;
    state_ = State::kError;
    return Status::Error(ErrorCode::kInternal,
                         "breakpoint stop with an invalid instruction pointer");
  }
  const std::uint64_t address = regs.rip - 1;
  Status restore = breakpoints_.RestoreForStep(pid_, address);
  if (!restore.ok()) {
    unsafe_to_detach_ = true;
    state_ = State::kError;
    return restore;
  }

  regs.rip = address;
  Status rewind = WriteRawRegisters(pid_, regs);
  if (!rewind.ok()) {
    Status replant = breakpoints_.Replant(pid_, address);
    unsafe_to_detach_ = true;
    state_ = State::kError;
    std::string message = rewind.message;
    if (!replant.ok()) {
      message += "; re-inserting the breakpoint also failed: " + replant.message;
    }
    return Status::Error(rewind.code, std::move(message));
  }

  step_over_bp_ = address;
  pending_signal_ = 0;
  unknown_stop_ = false;
  wait_phase_ = WaitPhase::kVisible;
  state_ = State::kStopped;

  out_event->kind = EventKind::kBreakpoint;
  out_event->signal = SIGTRAP;
  out_event->address = address;
  FillEventBase(out_event, status);
  FillSigInfo(out_event, info, have_info);
  return Status::Ok();
}

Status Session::Wait(Event* out_event) {
  if (out_event == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "event output must not be NULL");
  }
  Status state = RequireState(State::kRunning, "wait");
  if (!state.ok()) {
    return state;
  }
  *out_event = Event{};

  for (;;) {
    int status = 0;
    bool gone = false;
    Status wait_status = tracer::Wait(pid_, &status, &gone);
    if (!wait_status.ok()) {
      if (HasPlantedBreakpoints()) {
        unsafe_to_detach_ = true;
      }
      state_ = State::kError;
      return wait_status;
    }
    if (gone) {
      out_event->kind = EventKind::kExited;
      out_event->exit_code = -1;
      FillEventBase(out_event, 0);
      state_ = State::kExited;
      has_tracee_ = false;
      tracee_stopped_ = false;
      ClearTargetState();
      return Status::Ok();
    }

    if (WIFEXITED(status)) {
      out_event->kind = EventKind::kExited;
      out_event->exit_code = WEXITSTATUS(status);
      FillEventBase(out_event, status);
      state_ = State::kExited;
      has_tracee_ = false;
      tracee_stopped_ = false;
      ClearTargetState();
      return Status::Ok();
    }
    if (WIFSIGNALED(status)) {
      out_event->kind = EventKind::kSignaled;
      out_event->signal = WTERMSIG(status);
      FillEventBase(out_event, status);
      state_ = State::kExited;
      has_tracee_ = false;
      tracee_stopped_ = false;
      ClearTargetState();
      return Status::Ok();
    }
    if (!WIFSTOPPED(status)) {
      state_ = State::kError;
      return Status::Error(ErrorCode::kInternal,
                           "waitpid returned an unexpected status " + std::to_string(status));
    }

    tracee_stopped_ = true;
    maps_dirty_ = true;

    const std::uint32_t ptrace_event = PtraceEventOf(status);
    if (ptrace_event == PTRACE_EVENT_EXEC) {
      ClearTargetState();
      Status architecture = CheckTargetArchitecture(pid_);
      if (!architecture.ok()) {
        state_ = State::kError;
        return architecture;
      }
      state_ = State::kStopped;
      out_event->kind = EventKind::kExec;
      out_event->ptrace_event = ptrace_event;
      FillEventBase(out_event, status);
      return Status::Ok();
    }
    if (ptrace_event != 0) {
      Status replant = ReplantStepOver();
      if (!replant.ok()) {
        return replant;
      }
      pending_signal_ = 0;
      unknown_stop_ = false;
      wait_phase_ = WaitPhase::kVisible;
      state_ = State::kStopped;
      out_event->kind = EventKind::kPtrace;
      out_event->ptrace_event = ptrace_event;
      FillEventBase(out_event, status);
      return Status::Ok();
    }

    const int signal = WSTOPSIG(status);
    siginfo_t info{};
    bool have_info = false;
    Status info_status = tracer::GetSiginfo(pid_, &info, &have_info);
    if (!info_status.ok()) {
      if (HasPlantedBreakpoints()) {
        unsafe_to_detach_ = true;
      }
      state_ = State::kError;
      return info_status;
    }
    const int si_code = have_info ? info.si_code : 0;

    if (signal == SIGTRAP) {
      user_regs_struct regs{};
      Status regs_status = ReadRawRegisters(pid_, &regs);
      if (!regs_status.ok()) {
        if (HasPlantedBreakpoints()) {
          unsafe_to_detach_ = true;
        }
        state_ = State::kError;
        return regs_status;
      }

      const SoftwareBreakpoint* hit = regs.rip > 0 ? breakpoints_.Find(regs.rip - 1) : nullptr;
      const bool planted_hit = hit != nullptr && hit->planted;

      if (wait_phase_ == WaitPhase::kStepOverForContinue ||
          wait_phase_ == WaitPhase::kStepOverForStep) {
        const bool expected_step = have_info && si_code == TRAP_TRACE && !planted_hit;
        if (expected_step) {
          Status replant = ReplantStepOver();
          if (!replant.ok()) {
            return replant;
          }
          if (wait_phase_ == WaitPhase::kStepOverForStep) {
            wait_phase_ = WaitPhase::kVisible;
            state_ = State::kStopped;
            pending_signal_ = 0;
            unknown_stop_ = false;
            out_event->kind = EventKind::kStep;
            out_event->signal = SIGTRAP;
            FillEventBase(out_event, status);
            FillSigInfo(out_event, info, have_info);
            return Status::Ok();
          }

          wait_phase_ = WaitPhase::kVisible;
          bool resume_gone = false;
          Status resume_status = tracer::Resume(pid_, 0, false, &resume_gone);
          if (!resume_status.ok()) {
            tracee_stopped_ = true;
            state_ = State::kError;
            return resume_status;
          }
          tracee_stopped_ = false;
          continue;
        }

        // A different stop interrupted the step-over.  Put the breakpoint
        // back before reporting the stop, then classify it normally.
        Status replant = ReplantStepOver();
        if (!replant.ok()) {
          return replant;
        }
        wait_phase_ = WaitPhase::kVisible;
      }

      if (planted_hit) {
        return HandleBreakpointHit(status, regs, info, have_info, out_event);
      }

      if (have_info && si_code == TRAP_TRACE) {
        wait_phase_ = WaitPhase::kVisible;
        state_ = State::kStopped;
        pending_signal_ = 0;
        unknown_stop_ = false;
        out_event->kind = EventKind::kStep;
        out_event->signal = SIGTRAP;
        FillEventBase(out_event, status);
        FillSigInfo(out_event, info, have_info);
        return Status::Ok();
      }
      if (have_info && si_code == TRAP_BRKPT) {
        // The target executed its own int3, or a debugger-inserted trap that
        // is not one of ours.  Report it as a signal-delivery-stop.
        wait_phase_ = WaitPhase::kVisible;
        state_ = State::kStopped;
        pending_signal_ = SIGTRAP;
        unknown_stop_ = false;
        out_event->kind = EventKind::kSignal;
        out_event->signal = SIGTRAP;
        FillEventBase(out_event, status);
        FillSigInfo(out_event, info, have_info);
        return Status::Ok();
      }
      if (!have_info || si_code == TRAP_HWBKPT || si_code == SI_KERNEL) {
        wait_phase_ = WaitPhase::kVisible;
        state_ = State::kStopped;
        pending_signal_ = 0;
        unknown_stop_ = true;
        out_event->kind = EventKind::kUnknown;
        out_event->signal = SIGTRAP;
        FillEventBase(out_event, status);
        FillSigInfo(out_event, info, have_info);
        return Status::Error(ErrorCode::kUnknownStop,
                             "unrecognized SIGTRAP stop (si_code " + std::to_string(si_code) +
                                 ", rip " + HexAddress(regs.rip) +
                                 "); detach or quit. Hardware watchpoints are a v0.2 feature.");
      }

      // Other SIGTRAP variants (SI_TKILL, SI_USER, ...): a user-generated
      // trap.  Do not swallow it.
      wait_phase_ = WaitPhase::kVisible;
      state_ = State::kStopped;
      pending_signal_ = SIGTRAP;
      unknown_stop_ = false;
      out_event->kind = EventKind::kSignal;
      out_event->signal = SIGTRAP;
      FillEventBase(out_event, status);
      FillSigInfo(out_event, info, have_info);
      return Status::Ok();
    }

    // Signal-delivery-stop for a non-SIGTRAP signal.  If a step-over was in
    // progress, the original breakpoint byte must be restored before we stop.
    Status replant = ReplantStepOver();
    if (!replant.ok()) {
      return replant;
    }
    wait_phase_ = WaitPhase::kVisible;
    state_ = State::kStopped;
    pending_signal_ = signal;
    unknown_stop_ = false;
    out_event->kind = EventKind::kSignal;
    out_event->signal = signal;
    FillEventBase(out_event, status);
    FillSigInfo(out_event, info, have_info);
    return Status::Ok();
  }
}

Status Session::AddBreakpoint(std::uint64_t address, std::uint32_t kind, std::uint32_t* out_id) {
  Status state = RequireStopped("breakpoint insertion");
  if (!state.ok()) {
    return state;
  }
  if (kind != kSoftwareBreakpointKind) {
    return Status::Error(ErrorCode::kUnsupported,
                         "only software breakpoints are supported in ABI v1");
  }
  if (!IsCanonicalUserAddress(address)) {
    return Status::Error(
        ErrorCode::kInvalidArgument,
        "breakpoint address is not a canonical user address: " + HexAddress(address));
  }
  Status maps_status = EnsureMaps();
  if (!maps_status.ok()) {
    return maps_status;
  }
  if (!maps::ContainsExecutable(maps_, address)) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "breakpoint address " + HexAddress(address) +
                             " is not in an executable mapping of the target");
  }
  return breakpoints_.Insert(pid_, address, out_id);
}

Status Session::RemoveBreakpoint(std::uint64_t address) {
  Status state = RequireStopped("breakpoint removal");
  if (!state.ok()) {
    return state;
  }
  Status remove = breakpoints_.Remove(pid_, address);
  if (remove.ok() && step_over_bp_ && *step_over_bp_ == address) {
    step_over_bp_.reset();
  }
  return remove;
}

Status Session::RemoveAllBreakpoints() {
  Status state = RequireStopped("breakpoint removal");
  if (!state.ok()) {
    return state;
  }
  Status restore = breakpoints_.RestoreAll(pid_);
  if (step_over_bp_ && !breakpoints_.Contains(*step_over_bp_)) {
    step_over_bp_.reset();
  }
  return restore;
}

Status Session::GetRegisters(Registers* out) {
  Status state = RequireStopped("register read");
  if (!state.ok()) {
    return state;
  }
  return ReadRegisters(pid_, out);
}

Status Session::ReadMemory(std::uint64_t address, void* buffer, std::size_t size,
                           std::size_t* out_read) {
  Status state = RequireStopped("memory read");
  if (!state.ok()) {
    return state;
  }
  return memory::Read(pid_, address, buffer, size, out_read);
}

Status Session::WriteMemory(std::uint64_t address, const void* buffer, std::size_t size,
                            std::size_t* out_written) {
  if (out_written == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "out_written must not be NULL");
  }
  *out_written = 0;
  Status state = RequireStopped("memory write");
  if (!state.ok()) {
    return state;
  }
  if (size > memory::kMaxTransferBytes) {
    return Status::Error(ErrorCode::kInvalidArgument, "write size exceeds the transfer limit");
  }
  if (!ValidUserRange(address, size)) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "invalid or overflowing target address range");
  }
  if (size == 0) {
    return Status::Ok();
  }
  std::uint64_t end = 0;
  if (!CheckedAdd(address, static_cast<std::uint64_t>(size), &end)) {
    return Status::Error(ErrorCode::kInvalidArgument, "target address range overflows");
  }
  Status maps_status = EnsureMaps();
  if (!maps_status.ok()) {
    return maps_status;
  }
  if (!maps::RangeCovered(maps_, address, end)) {
    return Status::Error(ErrorCode::kMemory, "write range " + HexAddress(address) + ".." +
                                                 HexAddress(end) +
                                                 " is not fully mapped in the target");
  }
  return memory::Write(pid_, address, buffer, size, out_written);
}

Status Session::EnsureMaps() {
  if (!maps_dirty_) {
    return Status::Ok();
  }
  Result<std::vector<maps::MapEntry>> result = maps::Read(pid_);
  if (!result.ok()) {
    return result.status();
  }
  maps_ = std::move(result).value();
  maps_dirty_ = false;
  return Status::Ok();
}

Status Session::RefreshMaps() {
  Status state = RequireStopped("maps refresh");
  if (!state.ok()) {
    return state;
  }
  maps_dirty_ = true;
  return EnsureMaps();
}

Status Session::MapsCount(std::size_t* out_count) {
  if (out_count == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "out_count must not be NULL");
  }
  Status state = RequireStopped("maps query");
  if (!state.ok()) {
    return state;
  }
  Status maps_status = EnsureMaps();
  if (!maps_status.ok()) {
    return maps_status;
  }
  *out_count = maps_.size();
  return Status::Ok();
}

Status Session::GetMap(std::size_t index, maps::MapEntry* out) {
  if (out == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "map output must not be NULL");
  }
  Status state = RequireStopped("maps query");
  if (!state.ok()) {
    return state;
  }
  Status maps_status = EnsureMaps();
  if (!maps_status.ok()) {
    return maps_status;
  }
  if (index >= maps_.size()) {
    return Status::Error(ErrorCode::kNotFound, "map index is out of range");
  }
  *out = maps_[index];
  return Status::Ok();
}

Status Session::ResolveSymbol(std::string_view name, std::uint64_t* out_address) {
  Status state = RequireStopped("symbol resolution");
  if (!state.ok()) {
    return state;
  }
  return symbols_.Resolve(pid_, name, out_address);
}

Status Session::Disassemble(std::uint64_t address, std::size_t max_instructions,
                            std::vector<Instruction>* out) {
  Status state = RequireStopped("disassembly");
  if (!state.ok()) {
    return state;
  }
  return tinydbg::Disassemble(pid_, address, max_instructions, out);
}

Status Session::Detach() {
  Status state = RequireStopped("detach");
  if (!state.ok()) {
    return state;
  }
  if (unsafe_to_detach_) {
    return Status::Error(ErrorCode::kInvalidState,
                         "the target is in an unsafe state for detach (a breakpoint could "
                         "not be restored or RIP could not be rewound); destroy the session "
                         "instead. Attached targets are killed during that cleanup.");
  }

  Status restore = breakpoints_.RestoreAll(pid_);
  step_over_bp_.reset();
  if (!restore.ok()) {
    state_ = State::kError;
    return restore;
  }

  bool gone = false;
  Status detach = tracer::Detach(pid_, 0, &gone);
  if (!detach.ok()) {
    state_ = State::kError;
    return detach;
  }

  state_ = State::kDetached;
  has_tracee_ = false;
  tracee_stopped_ = false;
  ClearTargetState();
  return Status::Ok();
}

void Session::Cleanup() noexcept {
  if (!has_tracee_ || pid_ <= 0) {
    return;
  }

  if (spawned_) {
    tracer::KillAndReap(pid_);
    has_tracee_ = false;
    tracee_stopped_ = false;
    state_ = State::kExited;
    ClearTargetState();
    return;
  }

  if (!attached_) {
    tracer::KillAndReap(pid_);
    has_tracee_ = false;
    tracee_stopped_ = false;
    state_ = State::kExited;
    ClearTargetState();
    return;
  }

  bool stopped = tracee_stopped_;
  if (!stopped) {
    bool got_stop = false;
    int stop_status = 0;
    Status stop_result = tracer::StopForCleanup(pid_, &got_stop, &stop_status);
    if (!stop_result.ok() || !got_stop) {
      tracer::KillAndReap(pid_);
      has_tracee_ = false;
      tracee_stopped_ = false;
      state_ = State::kExited;
      ClearTargetState();
      return;
    }
    stopped = true;

    // The emergency SIGSTOP can uncover a breakpoint stop that the client
    // never waited for.  Undo that hit (restore the byte and rewind RIP)
    // before the normal restore-all path; otherwise detaching would resume
    // the target one byte into the original instruction.
    if (WIFSTOPPED(stop_status) && WSTOPSIG(stop_status) == SIGTRAP) {
      user_regs_struct regs{};
      Status regs_status = ReadRawRegisters(pid_, &regs);
      if (!regs_status.ok()) {
        unsafe_to_detach_ = true;
      } else {
        const SoftwareBreakpoint* hit = regs.rip > 0 ? breakpoints_.Find(regs.rip - 1) : nullptr;
        if (hit != nullptr && hit->planted) {
          const std::uint64_t address = regs.rip - 1;
          Status restore_for_step = breakpoints_.RestoreForStep(pid_, address);
          if (!restore_for_step.ok()) {
            unsafe_to_detach_ = true;
          } else {
            regs.rip = address;
            Status rewind = WriteRawRegisters(pid_, regs);
            if (!rewind.ok()) {
              unsafe_to_detach_ = true;
            }
          }
        }
      }
    }
  }
  tracee_stopped_ = stopped;

  Status restore = breakpoints_.RestoreAll(pid_);
  if (!restore.ok() || unsafe_to_detach_) {
    // Detaching with a 0xCC byte left in the target or with RIP past an int3
    // would corrupt the target's execution.  Killing is the safer last
    // resort; this is documented in docs/ptrace.md.
    tracer::KillAndReap(pid_);
    has_tracee_ = false;
    tracee_stopped_ = false;
    state_ = State::kExited;
    ClearTargetState();
    return;
  }

  bool gone = false;
  Status detach = tracer::Detach(pid_, 0, &gone);
  if (!detach.ok()) {
    tracer::KillAndReap(pid_);
    state_ = State::kExited;
  } else {
    state_ = State::kDetached;
  }
  has_tracee_ = false;
  tracee_stopped_ = false;
  ClearTargetState();
}

void Session::Destroy() noexcept {
  if (destroyed_) {
    return;
  }
  destroyed_ = true;
  try {
    Cleanup();
  } catch (...) {
    // A destructor must not propagate.  Nothing more can be done safely
    // here; the kernel still applies PTRACE_O_EXITKILL to spawned targets.
  }
}

}  // namespace tinydbg
