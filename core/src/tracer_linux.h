#ifndef TINYDBG_CORE_TRACER_LINUX_H_
#define TINYDBG_CORE_TRACER_LINUX_H_

#include <signal.h>
#include <sys/types.h>
#include <sys/user.h>

#include <cstdint>
#include <string>
#include <vector>

#include "error.h"

namespace tinydbg::tracer {

// Spawns program under ptrace using argv as its argument vector.  argv must
// be non-empty and argv[0] is normally program.  On success the child has
// exec'd, is stopped at the PTRACE_EVENT_EXEC stop, and has
// PTRACE_O_EXITKILL | PTRACE_O_TRACEEXEC enabled.
Status Spawn(const std::string& program, const std::vector<std::string>& argv, pid_t* out_pid);

// Attaches with PTRACE_ATTACH and consumes the initial stop.
Status Attach(pid_t pid);

// waitpid(pid, ..., __WALL), retrying EINTR.  If the tracee has disappeared,
// sets *out_gone and returns OK.
Status Wait(pid_t pid, int* out_status, bool* out_gone);

// PTRACE_CONT or PTRACE_SINGLESTEP with the given signal (0 or a signal).
// ESRCH is reported as *out_gone rather than an error.
Status Resume(pid_t pid, int signal, bool single_step, bool* out_gone);

Status GetRegs(pid_t pid, user_regs_struct* out);
Status SetRegs(pid_t pid, const user_regs_struct& regs);

// PTRACE_GETSIGINFO.  EINVAL means the kernel has no siginfo for this stop
// (for example some group-stops); *out_available is false and OK is returned.
Status GetSiginfo(pid_t pid, siginfo_t* out, bool* out_available);

// Word-aligned ptrace memory access.  PEEKDATA/POKEDATA are used for
// breakpoint patching because they can write executable, read-only text.
Status PeekWord(pid_t pid, std::uint64_t address, std::uint64_t* out);
Status PokeWord(pid_t pid, std::uint64_t address, std::uint64_t value);

Status Detach(pid_t pid, int signal, bool* out_gone);

// Cleanup helpers.  KillAndReap sends SIGKILL (ignoring ESRCH) and reaps the
// child if it is ours.  StopForCleanup sends SIGSTOP and waits for the stop;
// *out_stopped is false if the target exited or vanished first.  When it is
// true, *out_status is the raw waitpid status so the session can undo a
// breakpoint hit discovered during emergency cleanup.
Status KillAndReap(pid_t pid) noexcept;
Status StopForCleanup(pid_t pid, bool* out_stopped, int* out_status) noexcept;

}  // namespace tinydbg::tracer

#endif  // TINYDBG_CORE_TRACER_LINUX_H_
