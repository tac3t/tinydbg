#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tracer_linux.h"

#include <fcntl.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "unique_fd.h"

namespace tinydbg::tracer {
namespace {

void* AddressToPointer(std::uint64_t address) noexcept {
  return reinterpret_cast<void*>(static_cast<std::uintptr_t>(address));
}

void* SignalToPointer(int signal) noexcept {
  return reinterpret_cast<void*>(static_cast<std::uintptr_t>(static_cast<unsigned int>(signal)));
}

void* OptionsToPointer(unsigned long options) noexcept {
  return reinterpret_cast<void*>(static_cast<std::uintptr_t>(options));
}

// Async-signal-safe: called in the forked child.
void WriteErrnoToPipe(int fd) noexcept {
  int saved = errno;
  const char* data = reinterpret_cast<const char*>(&saved);
  std::size_t remaining = sizeof(saved);
  while (remaining > 0) {
    ssize_t written = ::write(fd, data, remaining);
    if (written > 0) {
      data += written;
      remaining -= static_cast<std::size_t>(written);
    } else if (written == -1 && errno == EINTR) {
      continue;
    } else {
      break;
    }
  }
}

int ReadErrnoFromPipe(int fd) noexcept {
  int value = 0;
  ssize_t got = ::read(fd, &value, sizeof(value));
  if (got != static_cast<ssize_t>(sizeof(value))) {
    return 0;
  }
  return value;
}

unsigned int PtraceEventOf(int status) noexcept { return static_cast<unsigned int>(status) >> 16U; }

Status WaitAlreadyDone(pid_t pid) noexcept {
  try {
    int status = 0;
    for (;;) {
      pid_t result = ::waitpid(pid, &status, __WALL);
      if (result == pid) {
        return Status::Ok();
      }
      if (result == -1 && errno == EINTR) {
        continue;
      }
      if (result == -1 && (errno == ECHILD || errno == ESRCH)) {
        return Status::Ok();
      }
      return Status::Error(ErrorCode::kSyscall,
                           "waitpid(" + std::to_string(pid) + "): " + ErrnoMessage(errno));
    }
  } catch (...) {
    return Status{ErrorCode::kInternal, {}};
  }
}

struct ChildGuard {
  pid_t pid = 0;
  bool active = true;

  ChildGuard(pid_t child, bool armed) : pid(child), active(armed) {}
  ~ChildGuard() {
    if (active && pid > 0) {
      KillAndReap(pid);
    }
  }

  ChildGuard(const ChildGuard&) = delete;
  ChildGuard& operator=(const ChildGuard&) = delete;

  void release() { active = false; }
};

}  // namespace

Status Spawn(const std::string& program, const std::vector<std::string>& argv, pid_t* out_pid) {
  if (program.empty() || argv.empty()) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "spawn requires a program and a non-empty argv");
  }

  int pipe_fds[2] = {-1, -1};
  if (::pipe2(pipe_fds, O_CLOEXEC) == -1) {
    return Status::Error(ErrorCode::kSpawn, "pipe2 failed: " + ErrnoMessage(errno));
  }
  UniqueFd read_fd(pipe_fds[0]);
  UniqueFd write_fd(pipe_fds[1]);

  // All allocations happen before fork(); the child only uses pointers into
  // these structures and async-signal-safe calls.
  std::vector<char*> child_argv;
  child_argv.reserve(argv.size() + 1);
  for (const std::string& argument : argv) {
    child_argv.push_back(const_cast<char*>(argument.c_str()));
  }
  child_argv.push_back(nullptr);
  const char* program_c_str = program.c_str();

  pid_t child = ::fork();
  if (child == -1) {
    return Status::Error(ErrorCode::kSpawn, "fork failed: " + ErrnoMessage(errno));
  }

  if (child == 0) {
    // Child: async-signal-safe calls only.
    read_fd.reset();
    if (::ptrace(PTRACE_TRACEME, 0, nullptr, nullptr) == -1) {
      WriteErrnoToPipe(write_fd.get());
      ::_exit(127);
    }
    if (::raise(SIGSTOP) != 0) {
      WriteErrnoToPipe(write_fd.get());
      ::_exit(127);
    }
    ::execvp(program_c_str, child_argv.data());
    WriteErrnoToPipe(write_fd.get());
    ::_exit(127);
  }

  write_fd.reset();
  ChildGuard child_guard(child, /*armed=*/true);
  const auto abandon_child = [&child, &child_guard]() {
    KillAndReap(child);
    child_guard.release();
  };

  int status = 0;
  bool gone = false;
  Status wait_status = Wait(child, &status, &gone);
  if (!wait_status.ok() || gone || !WIFSTOPPED(status)) {
    if (wait_status.ok()) {
      child_guard.release();
    } else {
      abandon_child();
    }
    int child_errno = ReadErrnoFromPipe(read_fd.get());
    std::string message = "failed to start '" + program + "'";
    if (child_errno != 0) {
      message += ": " + ErrnoMessage(child_errno);
    } else if (!wait_status.ok()) {
      message += ": " + wait_status.message;
    }
    return Status::Error(ErrorCode::kSpawn, std::move(message));
  }

  const unsigned long options = static_cast<unsigned long>(PTRACE_O_EXITKILL | PTRACE_O_TRACEEXEC);
  if (::ptrace(PTRACE_SETOPTIONS, child, nullptr, OptionsToPointer(options)) == -1) {
    Status error =
        Status::Error(ErrorCode::kPtrace, "PTRACE_SETOPTIONS failed for pid " +
                                              std::to_string(child) + ": " + ErrnoMessage(errno));
    abandon_child();
    return error;
  }

  bool resume_gone = false;
  Status resume_status = Resume(child, 0, false, &resume_gone);
  if (!resume_status.ok() || resume_gone) {
    // Even ESRCH can leave our child as an unreaped zombie; kill/reap here.
    abandon_child();
    if (!resume_status.ok()) {
      return resume_status;
    }
    int child_errno = ReadErrnoFromPipe(read_fd.get());
    std::string message = "failed to start '" + program + "'";
    if (child_errno != 0) {
      message += ": " + ErrnoMessage(child_errno);
    }
    return Status::Error(ErrorCode::kSpawn, std::move(message));
  }

  wait_status = Wait(child, &status, &gone);
  if (!wait_status.ok()) {
    abandon_child();
    return wait_status;
  }
  if (gone || WIFEXITED(status) || WIFSIGNALED(status)) {
    child_guard.release();
    int child_errno = ReadErrnoFromPipe(read_fd.get());
    std::string message = "failed to execute '" + program + "'";
    if (child_errno != 0) {
      message += ": " + ErrnoMessage(child_errno);
    } else if (WIFSIGNALED(status)) {
      message += ": terminated by signal " + std::to_string(WTERMSIG(status));
    } else if (WIFEXITED(status)) {
      message += ": exited with status " + std::to_string(WEXITSTATUS(status));
    }
    return Status::Error(ErrorCode::kSpawn, std::move(message));
  }
  if (!WIFSTOPPED(status) || PtraceEventOf(status) != PTRACE_EVENT_EXEC) {
    std::string message =
        "unexpected stop while starting '" + program + "' (status " + std::to_string(status) + ")";
    abandon_child();
    return Status::Error(ErrorCode::kSpawn, std::move(message));
  }

  child_guard.release();
  *out_pid = child;
  return Status::Ok();
}

Status Attach(pid_t pid) {
  if (pid <= 0) {
    return Status::Error(ErrorCode::kInvalidArgument, "pid must be a positive integer");
  }
  if (::ptrace(PTRACE_ATTACH, pid, nullptr, nullptr) == -1) {
    if (errno == EPERM) {
      return Status::Error(ErrorCode::kPermission,
                           "ptrace attach to pid " + std::to_string(pid) +
                               " was denied: " + ErrnoMessage(errno) +
                               ". The kernel may restrict ptrace (Yama ptrace_scope). Use a "
                               "same-user process that is your child, or a Linux VM/container "
                               "with a policy that permits your use case. tinydbg does not "
                               "disable or bypass kernel security settings.");
    }
    if (errno == ESRCH) {
      return Status::Error(ErrorCode::kNotFound, "no such process: pid " + std::to_string(pid));
    }
    return Status::Error(ErrorCode::kPtrace, "PTRACE_ATTACH to pid " + std::to_string(pid) +
                                                 " failed: " + ErrnoMessage(errno));
  }

  struct AttachGuard {
    pid_t pid = 0;
    bool active = true;

    ~AttachGuard() {
      if (active) {
        ::ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
      }
    }

    void release() { active = false; }
  };
  AttachGuard attach_guard{pid, true};

  int status = 0;
  bool gone = false;
  Status wait_status = Wait(pid, &status, &gone);
  if (!wait_status.ok()) {
    return wait_status;
  }
  if (gone) {
    return Status::Error(ErrorCode::kNotFound,
                         "target pid " + std::to_string(pid) + " disappeared while attaching");
  }
  if (!WIFSTOPPED(status)) {
    return Status::Error(ErrorCode::kNotFound,
                         "target pid " + std::to_string(pid) + " exited while attaching");
  }
  attach_guard.release();
  return Status::Ok();
}

Status Wait(pid_t pid, int* out_status, bool* out_gone) {
  if (pid <= 0 || out_status == nullptr || out_gone == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "invalid waitpid arguments");
  }
  for (;;) {
    int status = 0;
    pid_t result = ::waitpid(pid, &status, __WALL);
    if (result == pid) {
      *out_status = status;
      *out_gone = false;
      return Status::Ok();
    }
    if (result == -1 && errno == EINTR) {
      continue;
    }
    if (result == -1 && (errno == ECHILD || errno == ESRCH)) {
      *out_status = 0;
      *out_gone = true;
      return Status::Ok();
    }
    return Status::Error(ErrorCode::kSyscall,
                         "waitpid(" + std::to_string(pid) + ") failed: " + ErrnoMessage(errno));
  }
}

Status Resume(pid_t pid, int signal, bool single_step, bool* out_gone) {
  if (pid <= 0 || out_gone == nullptr || signal < 0) {
    return Status::Error(ErrorCode::kInvalidArgument, "invalid resume arguments");
  }
  auto request = single_step ? PTRACE_SINGLESTEP : PTRACE_CONT;
  if (::ptrace(request, pid, nullptr, SignalToPointer(signal)) == -1) {
    if (errno == ESRCH) {
      *out_gone = true;
      return Status::Ok();
    }
    return Status::Error(ErrorCode::kPtrace,
                         std::string(single_step ? "PTRACE_SINGLESTEP" : "PTRACE_CONT") +
                             " failed for pid " + std::to_string(pid) + ": " + ErrnoMessage(errno));
  }
  *out_gone = false;
  return Status::Ok();
}

Status GetRegs(pid_t pid, user_regs_struct* out) {
  if (pid <= 0 || out == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "invalid getregs arguments");
  }
  if (::ptrace(PTRACE_GETREGS, pid, nullptr, out) == -1) {
    return Status::Error(ErrorCode::kPtrace, "PTRACE_GETREGS failed for pid " +
                                                 std::to_string(pid) + ": " + ErrnoMessage(errno));
  }
  return Status::Ok();
}

Status SetRegs(pid_t pid, const user_regs_struct& regs) {
  if (pid <= 0) {
    return Status::Error(ErrorCode::kInvalidArgument, "invalid setregs pid");
  }
  if (::ptrace(PTRACE_SETREGS, pid, nullptr, const_cast<user_regs_struct*>(&regs)) == -1) {
    return Status::Error(ErrorCode::kPtrace, "PTRACE_SETREGS failed for pid " +
                                                 std::to_string(pid) + ": " + ErrnoMessage(errno));
  }
  return Status::Ok();
}

Status GetSiginfo(pid_t pid, siginfo_t* out, bool* out_available) {
  if (pid <= 0 || out == nullptr || out_available == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "invalid getsiginfo arguments");
  }
  siginfo_t info{};
  if (::ptrace(PTRACE_GETSIGINFO, pid, nullptr, &info) == -1) {
    if (errno == EINVAL) {
      *out_available = false;
      return Status::Ok();
    }
    return Status::Error(ErrorCode::kPtrace, "PTRACE_GETSIGINFO failed for pid " +
                                                 std::to_string(pid) + ": " + ErrnoMessage(errno));
  }
  *out = info;
  *out_available = true;
  return Status::Ok();
}

Status PeekWord(pid_t pid, std::uint64_t address, std::uint64_t* out) {
  if (pid <= 0 || out == nullptr || (address % sizeof(long)) != 0) {
    return Status::Error(ErrorCode::kInvalidArgument, "invalid peek address/alignment");
  }
  errno = 0;
  long value = ::ptrace(PTRACE_PEEKDATA, pid, AddressToPointer(address), nullptr);
  if (value == -1 && errno != 0) {
    return Status::Error(ErrorCode::kPtrace, "PTRACE_PEEKDATA at " + HexAddress(address) +
                                                 " failed: " + ErrnoMessage(errno));
  }
  std::uint64_t result = 0;
  std::memcpy(&result, &value, sizeof(result));
  *out = result;
  return Status::Ok();
}

Status PokeWord(pid_t pid, std::uint64_t address, std::uint64_t value) {
  if (pid <= 0 || (address % sizeof(long)) != 0) {
    return Status::Error(ErrorCode::kInvalidArgument, "invalid poke address/alignment");
  }
  if (::ptrace(PTRACE_POKEDATA, pid, AddressToPointer(address), AddressToPointer(value)) == -1) {
    return Status::Error(ErrorCode::kPtrace, "PTRACE_POKEDATA at " + HexAddress(address) +
                                                 " failed: " + ErrnoMessage(errno));
  }
  return Status::Ok();
}

Status Detach(pid_t pid, int signal, bool* out_gone) {
  if (pid <= 0 || out_gone == nullptr || signal < 0) {
    return Status::Error(ErrorCode::kInvalidArgument, "invalid detach arguments");
  }
  if (::ptrace(PTRACE_DETACH, pid, nullptr, SignalToPointer(signal)) == -1) {
    if (errno == ESRCH) {
      *out_gone = true;
      return Status::Ok();
    }
    return Status::Error(ErrorCode::kPtrace, "PTRACE_DETACH failed for pid " + std::to_string(pid) +
                                                 ": " + ErrnoMessage(errno));
  }
  *out_gone = false;
  return Status::Ok();
}

Status KillAndReap(pid_t pid) noexcept {
  try {
    if (pid <= 0) {
      return Status::Ok();
    }
    if (::kill(pid, SIGKILL) == -1 && errno != ESRCH) {
      // Fall through to waitpid: the process may already be gone.
    }
    return WaitAlreadyDone(pid);
  } catch (...) {
    return Status{ErrorCode::kInternal, {}};
  }
}

Status StopForCleanup(pid_t pid, bool* out_stopped, int* out_status) noexcept {
  try {
    if (out_stopped == nullptr || out_status == nullptr) {
      return Status{ErrorCode::kInvalidArgument, {}};
    }
    *out_stopped = false;
    *out_status = 0;
    if (pid <= 0) {
      return Status::Ok();
    }
    if (::kill(pid, SIGSTOP) == -1) {
      if (errno == ESRCH) {
        return Status::Ok();
      }
      return Status::Error(ErrorCode::kSyscall, "kill(SIGSTOP) failed: " + ErrnoMessage(errno));
    }
    int status = 0;
    bool gone = false;
    Status wait_status = Wait(pid, &status, &gone);
    if (!wait_status.ok()) {
      return wait_status;
    }
    if (gone) {
      return Status::Ok();
    }
    *out_status = status;
    *out_stopped = WIFSTOPPED(status) != 0;
    return Status::Ok();
  } catch (...) {
    return Status{ErrorCode::kInternal, {}};
  }
}

}  // namespace tinydbg::tracer
