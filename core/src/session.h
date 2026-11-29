#ifndef TINYDBG_CORE_SESSION_H_
#define TINYDBG_CORE_SESSION_H_

#include <signal.h>
#include <sys/types.h>
#include <sys/user.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "breakpoints_software.h"
#include "disasm_capstone.h"
#include "error.h"
#include "maps_linux.h"
#include "registers_x86_64.h"
#include "symbols_elf.h"

namespace tinydbg {

enum class State {
  kCreated,
  kStopped,
  kRunning,
  kExited,
  kDetached,
  kError,
};

enum class EventKind {
  kNone,
  kBreakpoint,
  kStep,
  kWatchpoint,
  kSignal,
  kExec,
  kPtrace,
  kExited,
  kSignaled,
  kUnknown,
};

struct Event {
  EventKind kind = EventKind::kNone;
  std::uint32_t ptrace_event = 0;
  std::int32_t pid = 0;
  std::int32_t tid = 0;
  std::int32_t signal = 0;
  std::int32_t siginfo_code = 0;
  std::int32_t exit_code = 0;
  std::int32_t siginfo_pid = 0;
  std::uint32_t siginfo_uid = 0;
  std::int32_t raw_status = 0;
  std::uint64_t address = 0;
  std::uint64_t siginfo_addr = 0;
};

// Owns one tracee and all debugger state.  Not thread-safe; use only on the
// thread that created it.  Destroy() is the last-resort cleanup path.
class Session {
 public:
  static Result<std::unique_ptr<Session>> Create();

  Session();
  ~Session();

  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  Status Spawn(const std::string& program, const std::vector<std::string>& argv);
  Status Attach(std::int32_t pid);

  Status Continue();
  Status Step();
  Status Wait(Event* out_event);

  Status AddBreakpoint(std::uint64_t address, std::uint32_t kind, std::uint32_t* out_id);
  Status RemoveBreakpoint(std::uint64_t address);
  Status RemoveAllBreakpoints();

  Status GetRegisters(Registers* out);
  Status ReadMemory(std::uint64_t address, void* buffer, std::size_t size, std::size_t* out_read);
  Status WriteMemory(std::uint64_t address, const void* buffer, std::size_t size,
                     std::size_t* out_written);

  Status RefreshMaps();
  Status MapsCount(std::size_t* out_count);
  Status GetMap(std::size_t index, maps::MapEntry* out);

  Status ResolveSymbol(std::string_view name, std::uint64_t* out_address);
  Status Disassemble(std::uint64_t address, std::size_t max_instructions,
                     std::vector<Instruction>* out);

  Status Detach();

  // Restores breakpoints, detaches attached targets, kills spawned targets,
  // and reaps.  Idempotent and noexcept; called by the destructor.
  void Destroy() noexcept;

  void SetLastError(std::string message) { last_error_ = std::move(message); }
  const std::string& last_error() const { return last_error_; }

  // True when called on the thread that created the session.
  bool CheckThread() const;

  State state() const { return state_; }
  pid_t pid() const { return pid_; }
  bool has_tracee() const { return has_tracee_; }

 private:
  enum class WaitPhase {
    kVisible,
    kStepOverForContinue,
    kStepOverForStep,
  };

  Status RequireState(State expected, const char* operation) const;
  Status RequireStopped(const char* operation) const;
  Status EnsureMaps();
  void ClearTargetState();

  Status ResumeExecution(int signal, bool single_step, WaitPhase phase);
  Status ReplantStepOver();
  Status HandleBreakpointHit(int status, user_regs_struct regs, const siginfo_t& info,
                             bool have_info, Event* out_event);
  void FillEventBase(Event* out_event, int status) const;
  void FillSigInfo(Event* out_event, const siginfo_t& info, bool have_info) const;
  bool HasPlantedBreakpoints() const;

  void Cleanup() noexcept;

  State state_ = State::kCreated;
  pid_t pid_ = 0;
  bool attached_ = false;
  bool spawned_ = false;
  bool has_tracee_ = false;
  bool tracee_stopped_ = false;
  bool unknown_stop_ = false;
  bool unsafe_to_detach_ = false;
  bool destroyed_ = false;
  int pending_signal_ = 0;
  WaitPhase wait_phase_ = WaitPhase::kVisible;
  std::optional<std::uint64_t> step_over_bp_;

  BreakpointTable breakpoints_;
  SymbolResolver symbols_;
  std::vector<maps::MapEntry> maps_;
  bool maps_dirty_ = true;

  std::string last_error_;
  std::thread::id owner_thread_;
};

}  // namespace tinydbg

#endif  // TINYDBG_CORE_SESSION_H_
