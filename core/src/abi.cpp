#include "tinydbg/tinydbg.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "breakpoints_software.h"
#include "error.h"
#include "maps_linux.h"
#include "session.h"

// The ABI header uses explicitly-sized built-in typedefs; verify them on the
// supported target.
static_assert(sizeof(tdbg_u8) == 1, "tdbg_u8 must be 1 byte");
static_assert(sizeof(tdbg_u16) == 2, "tdbg_u16 must be 2 bytes");
static_assert(sizeof(tdbg_u32) == 4, "tdbg_u32 must be 4 bytes");
static_assert(sizeof(tdbg_u64) == 8, "tdbg_u64 must be 8 bytes");
static_assert(sizeof(tdbg_i32) == 4, "tdbg_i32 must be 4 bytes");
static_assert(sizeof(tdbg_i64) == 8, "tdbg_i64 must be 8 bytes");
static_assert(sizeof(tdbg_size_t) == sizeof(std::size_t),
              "tdbg_size_t must match size_t on the supported target");

static_assert(sizeof(tdbg_event) == 80, "ABI v1 tdbg_event layout changed");
static_assert(sizeof(tdbg_regs) == 216, "ABI v1 tdbg_regs layout changed");
static_assert(sizeof(tdbg_map_info) == 56, "ABI v1 tdbg_map_info layout changed");
static_assert(sizeof(tdbg_insn) == 232, "ABI v1 tdbg_insn layout changed");

static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kOk) == TDBG_OK,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kInvalidArgument) ==
                  TDBG_ERR_INVALID_ARGUMENT,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kInvalidState) ==
                  TDBG_ERR_INVALID_STATE,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kNotFound) == TDBG_ERR_NOT_FOUND,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kSyscall) == TDBG_ERR_SYSCALL,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kPtrace) == TDBG_ERR_PTRACE,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kUnsupported) == TDBG_ERR_UNSUPPORTED,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kIo) == TDBG_ERR_IO,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kParse) == TDBG_ERR_PARSE,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kUnknownStop) == TDBG_ERR_UNKNOWN_STOP,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kInternal) == TDBG_ERR_INTERNAL,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kMemory) == TDBG_ERR_MEMORY,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kBufferTooSmall) ==
                  TDBG_ERR_BUFFER_TOO_SMALL,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kPermission) == TDBG_ERR_PERMISSION,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kWrongThread) == TDBG_ERR_WRONG_THREAD,
              "ErrorCode mapping drifted");
static_assert(static_cast<std::uint32_t>(tinydbg::ErrorCode::kSpawn) == TDBG_ERR_SPAWN,
              "ErrorCode mapping drifted");
static_assert(tinydbg::kSoftwareBreakpointKind == TDBG_BREAKPOINT_SOFTWARE,
              "breakpoint kind mapping drifted");
static_assert(tinydbg::maps::prot::kRead == TDBG_MAP_READ, "map prot drifted");
static_assert(tinydbg::maps::prot::kWrite == TDBG_MAP_WRITE, "map prot drifted");
static_assert(tinydbg::maps::prot::kExec == TDBG_MAP_EXEC, "map prot drifted");
static_assert(tinydbg::maps::prot::kShared == TDBG_MAP_SHARED, "map prot drifted");

namespace {

constexpr std::size_t kMaxProgramBytes = 1024U * 1024U;
constexpr std::size_t kMaxArgumentCount = 16384U;
constexpr std::size_t kMaxArgumentBytes = 8U * 1024U * 1024U;
constexpr std::size_t kMaxSymbolBytes = 4096U;

using tinydbg::Session;

Session* SessionFrom(const tdbg_session* handle) {
  return reinterpret_cast<Session*>(const_cast<tdbg_session*>(handle));
}

void SetErrorNoThrow(const tdbg_session* handle, std::string_view message) noexcept {
  if (handle == nullptr) {
    return;
  }
  try {
    SessionFrom(handle)->SetLastError(std::string(message));
  } catch (...) {
    // Diagnostics must never throw out of the ABI.
  }
}

tdbg_status AbiStatus(tinydbg::ErrorCode code) {
  using tinydbg::ErrorCode;
  switch (code) {
    case ErrorCode::kOk:
      return TDBG_OK;
    case ErrorCode::kInvalidArgument:
      return TDBG_ERR_INVALID_ARGUMENT;
    case ErrorCode::kInvalidState:
      return TDBG_ERR_INVALID_STATE;
    case ErrorCode::kNotFound:
      return TDBG_ERR_NOT_FOUND;
    case ErrorCode::kSyscall:
      return TDBG_ERR_SYSCALL;
    case ErrorCode::kPtrace:
      return TDBG_ERR_PTRACE;
    case ErrorCode::kUnsupported:
      return TDBG_ERR_UNSUPPORTED;
    case ErrorCode::kIo:
      return TDBG_ERR_IO;
    case ErrorCode::kParse:
      return TDBG_ERR_PARSE;
    case ErrorCode::kUnknownStop:
      return TDBG_ERR_UNKNOWN_STOP;
    case ErrorCode::kInternal:
      return TDBG_ERR_INTERNAL;
    case ErrorCode::kMemory:
      return TDBG_ERR_MEMORY;
    case ErrorCode::kBufferTooSmall:
      return TDBG_ERR_BUFFER_TOO_SMALL;
    case ErrorCode::kPermission:
      return TDBG_ERR_PERMISSION;
    case ErrorCode::kWrongThread:
      return TDBG_ERR_WRONG_THREAD;
    case ErrorCode::kSpawn:
      return TDBG_ERR_SPAWN;
  }
  return TDBG_ERR_INTERNAL;
}

tdbg_status Fail(const tdbg_session* handle, const tinydbg::Status& status) {
  SetErrorNoThrow(handle, status.message);
  return AbiStatus(status.code);
}

template <typename Function>
tdbg_status Guard(const tdbg_session* handle, Function&& function) noexcept {
  try {
    return function();
  } catch (const std::bad_alloc&) {
    SetErrorNoThrow(handle, "out of memory");
    return TDBG_ERR_INTERNAL;
  } catch (const std::exception& error) {
    SetErrorNoThrow(handle, error.what());
    return TDBG_ERR_INTERNAL;
  } catch (...) {
    SetErrorNoThrow(handle, "unknown internal error");
    return TDBG_ERR_INTERNAL;
  }
}

tdbg_status RequireOwner(const tdbg_session* handle) {
  if (SessionFrom(handle)->CheckThread()) {
    return TDBG_OK;
  }
  SetErrorNoThrow(handle,
                  "session used from a thread other than the thread that "
                  "created it");
  return TDBG_ERR_WRONG_THREAD;
}

tdbg_u32 AbiState(tinydbg::State state) {
  switch (state) {
    case tinydbg::State::kCreated:
      return TDBG_STATE_CREATED;
    case tinydbg::State::kStopped:
      return TDBG_STATE_STOPPED;
    case tinydbg::State::kRunning:
      return TDBG_STATE_RUNNING;
    case tinydbg::State::kExited:
      return TDBG_STATE_EXITED;
    case tinydbg::State::kDetached:
      return TDBG_STATE_DETACHED;
    case tinydbg::State::kError:
      return TDBG_STATE_ERROR;
  }
  return TDBG_STATE_ERROR;
}

tdbg_u32 AbiEventKind(tinydbg::EventKind kind) {
  switch (kind) {
    case tinydbg::EventKind::kNone:
      return TDBG_EVENT_NONE;
    case tinydbg::EventKind::kBreakpoint:
      return TDBG_EVENT_BREAKPOINT;
    case tinydbg::EventKind::kStep:
      return TDBG_EVENT_STEP;
    case tinydbg::EventKind::kWatchpoint:
      return TDBG_EVENT_WATCHPOINT;
    case tinydbg::EventKind::kSignal:
      return TDBG_EVENT_SIGNAL;
    case tinydbg::EventKind::kExec:
      return TDBG_EVENT_EXEC;
    case tinydbg::EventKind::kPtrace:
      return TDBG_EVENT_PTRACE;
    case tinydbg::EventKind::kExited:
      return TDBG_EVENT_EXITED;
    case tinydbg::EventKind::kSignaled:
      return TDBG_EVENT_SIGNALED;
    case tinydbg::EventKind::kUnknown:
      return TDBG_EVENT_UNKNOWN;
  }
  return TDBG_EVENT_UNKNOWN;
}

void FillEvent(const tinydbg::Event& event, tdbg_event* out) {
  out->kind = AbiEventKind(event.kind);
  out->ptrace_event = event.ptrace_event;
  out->pid = event.pid;
  out->tid = event.tid;
  out->signal = event.signal;
  out->siginfo_code = event.siginfo_code;
  out->exit_code = event.exit_code;
  out->siginfo_pid = event.siginfo_pid;
  out->siginfo_uid = event.siginfo_uid;
  out->raw_status = event.raw_status;
  out->flags = 0;
  out->reserved0 = 0;
  out->address = event.address;
  out->siginfo_addr = event.siginfo_addr;
  out->reserved1 = 0;
}

void FillRegs(const tinydbg::Registers& regs, tdbg_regs* out) {
  out->rax = regs.rax;
  out->rbx = regs.rbx;
  out->rcx = regs.rcx;
  out->rdx = regs.rdx;
  out->rsi = regs.rsi;
  out->rdi = regs.rdi;
  out->rbp = regs.rbp;
  out->rsp = regs.rsp;
  out->r8 = regs.r8;
  out->r9 = regs.r9;
  out->r10 = regs.r10;
  out->r11 = regs.r11;
  out->r12 = regs.r12;
  out->r13 = regs.r13;
  out->r14 = regs.r14;
  out->r15 = regs.r15;
  out->rip = regs.rip;
  out->rflags = regs.rflags;
  out->cs = regs.cs;
  out->ss = regs.ss;
  out->ds = regs.ds;
  out->es = regs.es;
  out->fs = regs.fs;
  out->gs = regs.gs;
  out->fs_base = regs.fs_base;
  out->gs_base = regs.gs_base;
}

void FillMap(const tinydbg::maps::MapEntry& map, tdbg_map_info* out) {
  out->start = map.start;
  out->end = map.end;
  out->offset = map.offset;
  out->inode = map.inode;
  out->prot = map.prot;
  out->device_major = map.device_major;
  out->device_minor = map.device_minor;
  out->reserved0 = 0;
}

// Returns true when the source was truncated.
bool CopyFixedString(char* destination, std::size_t capacity, const std::string& source) {
  const std::size_t copied = std::min(source.size(), capacity - 1);
  std::memcpy(destination, source.data(), copied);
  destination[copied] = '\0';
  return copied < source.size();
}

}  // namespace

extern "C" TDBG_API unsigned int tdbg_abi_version(void) { return TDBG_ABI_VERSION; }

extern "C" TDBG_API const char* tdbg_status_string(tdbg_status status) {
  switch (status) {
    case TDBG_OK:
      return "TDBG_OK";
    case TDBG_ERR_INVALID_ARGUMENT:
      return "TDBG_ERR_INVALID_ARGUMENT";
    case TDBG_ERR_INVALID_STATE:
      return "TDBG_ERR_INVALID_STATE";
    case TDBG_ERR_NOT_FOUND:
      return "TDBG_ERR_NOT_FOUND";
    case TDBG_ERR_SYSCALL:
      return "TDBG_ERR_SYSCALL";
    case TDBG_ERR_PTRACE:
      return "TDBG_ERR_PTRACE";
    case TDBG_ERR_UNSUPPORTED:
      return "TDBG_ERR_UNSUPPORTED";
    case TDBG_ERR_IO:
      return "TDBG_ERR_IO";
    case TDBG_ERR_PARSE:
      return "TDBG_ERR_PARSE";
    case TDBG_ERR_UNKNOWN_STOP:
      return "TDBG_ERR_UNKNOWN_STOP";
    case TDBG_ERR_INTERNAL:
      return "TDBG_ERR_INTERNAL";
    case TDBG_ERR_MEMORY:
      return "TDBG_ERR_MEMORY";
    case TDBG_ERR_BUFFER_TOO_SMALL:
      return "TDBG_ERR_BUFFER_TOO_SMALL";
    case TDBG_ERR_PERMISSION:
      return "TDBG_ERR_PERMISSION";
    case TDBG_ERR_WRONG_THREAD:
      return "TDBG_ERR_WRONG_THREAD";
    case TDBG_ERR_SPAWN:
      return "TDBG_ERR_SPAWN";
  }
  return "TDBG_ERR_UNKNOWN_STATUS";
}

extern "C" TDBG_API tdbg_status tdbg_session_create(tdbg_session** out_session) {
  if (out_session == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(nullptr, [&]() -> tdbg_status {
    *out_session = nullptr;
    auto session = std::make_unique<tinydbg::Session>();
    *out_session = reinterpret_cast<tdbg_session*>(session.release());
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_session_destroy(tdbg_session* session) {
  if (session == nullptr) {
    return TDBG_OK;
  }
  try {
    Session* implementation = SessionFrom(session);
    implementation->Destroy();
    delete implementation;
    return TDBG_OK;
  } catch (const std::bad_alloc&) {
    return TDBG_ERR_INTERNAL;
  } catch (...) {
    return TDBG_ERR_INTERNAL;
  }
}

extern "C" TDBG_API tdbg_status tdbg_session_state(const tdbg_session* session,
                                                   tdbg_u32* out_state) {
  if (session == nullptr || out_state == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    *out_state = AbiState(SessionFrom(session)->state());
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_session_pid(const tdbg_session* session, tdbg_i32* out_pid) {
  if (session == nullptr || out_pid == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    *out_pid = static_cast<tdbg_i32>(SessionFrom(session)->pid());
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_last_error(const tdbg_session* session, char* buf,
                                                tdbg_size_t* len) {
  if (session == nullptr || len == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    const std::string& message = SessionFrom(session)->last_error();
    const std::size_t required = message.size() + 1;
    if (buf == nullptr) {
      *len = static_cast<tdbg_size_t>(required);
      return TDBG_OK;
    }
    if (*len < required) {
      *len = static_cast<tdbg_size_t>(required);
      return TDBG_ERR_BUFFER_TOO_SMALL;
    }
    std::memcpy(buf, message.data(), message.size());
    buf[message.size()] = '\0';
    *len = static_cast<tdbg_size_t>(required);
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_spawn(tdbg_session* session, const char* program,
                                           const char* const* argv) {
  if (session == nullptr || program == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    const std::size_t program_length = std::strlen(program);
    if (program_length == 0 || program_length > kMaxProgramBytes) {
      return TDBG_ERR_INVALID_ARGUMENT;
    }

    std::vector<std::string> arguments;
    if (argv == nullptr) {
      arguments.emplace_back(program, program_length);
    } else {
      bool terminated = false;
      std::size_t total_bytes = 0;
      for (std::size_t index = 0; index < kMaxArgumentCount; ++index) {
        const char* argument = argv[index];
        if (argument == nullptr) {
          terminated = true;
          break;
        }
        const std::size_t length = std::strlen(argument);
        if (length > kMaxArgumentBytes || total_bytes > kMaxArgumentBytes - length) {
          return TDBG_ERR_INVALID_ARGUMENT;
        }
        total_bytes += length;
        arguments.emplace_back(argument, length);
      }
      if (!terminated) {
        return TDBG_ERR_INVALID_ARGUMENT;
      }
      if (arguments.empty()) {
        arguments.emplace_back(program, program_length);
      }
    }

    tinydbg::Status status =
        SessionFrom(session)->Spawn(std::string(program, program_length), arguments);
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_attach(tdbg_session* session, tdbg_i32 pid) {
  if (session == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::Status status = SessionFrom(session)->Attach(pid);
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_continue(tdbg_session* session) {
  if (session == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::Status status = SessionFrom(session)->Continue();
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_step(tdbg_session* session) {
  if (session == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::Status status = SessionFrom(session)->Step();
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_wait(tdbg_session* session, tdbg_event* out_event) {
  if (session == nullptr || out_event == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  if (out_event->struct_size < sizeof(tdbg_event)) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  const tdbg_size_t caller_size = out_event->struct_size;
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::Event event;
    tinydbg::Status status = SessionFrom(session)->Wait(&event);
    FillEvent(event, out_event);
    out_event->struct_size = caller_size;
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_breakpoint_add(tdbg_session* session, tdbg_u64 address,
                                                    tdbg_u32 kind, tdbg_u32* out_id) {
  if (session == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tdbg_u32 id = 0;
    tinydbg::Status status = SessionFrom(session)->AddBreakpoint(address, kind, &id);
    if (!status.ok()) {
      return Fail(session, status);
    }
    if (out_id != nullptr) {
      *out_id = id;
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_breakpoint_remove(tdbg_session* session, tdbg_u64 address) {
  if (session == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::Status status = SessionFrom(session)->RemoveBreakpoint(address);
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_breakpoint_remove_all(tdbg_session* session) {
  if (session == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::Status status = SessionFrom(session)->RemoveAllBreakpoints();
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_get_regs(tdbg_session* session, tdbg_regs* out_regs) {
  if (session == nullptr || out_regs == nullptr || out_regs->struct_size < sizeof(tdbg_regs)) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::Registers regs;
    tinydbg::Status status = SessionFrom(session)->GetRegisters(&regs);
    if (!status.ok()) {
      return Fail(session, status);
    }
    FillRegs(regs, out_regs);
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_read_memory(tdbg_session* session, tdbg_u64 address,
                                                 void* buffer, tdbg_size_t size,
                                                 tdbg_size_t* out_read) {
  if (session == nullptr || (size > 0 && buffer == nullptr)) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    std::size_t read = 0;
    tinydbg::Status status =
        SessionFrom(session)->ReadMemory(address, buffer, static_cast<std::size_t>(size), &read);
    if (out_read != nullptr) {
      *out_read = static_cast<tdbg_size_t>(read);
    }
    if (!status.ok()) {
      return Fail(session, status);
    }
    if (read < size && out_read == nullptr) {
      SetErrorNoThrow(session,
                      "the memory read was partial and the caller did not provide "
                      "out_read");
      return TDBG_ERR_MEMORY;
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_write_memory(tdbg_session* session, tdbg_u64 address,
                                                  const void* buffer, tdbg_size_t size,
                                                  tdbg_size_t* out_written) {
  if (session == nullptr || (size > 0 && buffer == nullptr)) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    std::size_t written = 0;
    tinydbg::Status status = SessionFrom(session)->WriteMemory(
        address, buffer, static_cast<std::size_t>(size), &written);
    if (out_written != nullptr) {
      *out_written = static_cast<tdbg_size_t>(written);
    }
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_maps_refresh(tdbg_session* session) {
  if (session == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::Status status = SessionFrom(session)->RefreshMaps();
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_maps_count(tdbg_session* session, tdbg_size_t* out_count) {
  if (session == nullptr || out_count == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    std::size_t count = 0;
    tinydbg::Status status = SessionFrom(session)->MapsCount(&count);
    if (!status.ok()) {
      return Fail(session, status);
    }
    *out_count = static_cast<tdbg_size_t>(count);
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_maps_get(tdbg_session* session, tdbg_size_t index,
                                              tdbg_map_info* out_map, char* path_buf,
                                              tdbg_size_t* inout_path_len) {
  if (session == nullptr || out_map == nullptr || inout_path_len == nullptr ||
      out_map->struct_size < sizeof(tdbg_map_info)) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::maps::MapEntry map;
    tinydbg::Status status = SessionFrom(session)->GetMap(static_cast<std::size_t>(index), &map);
    if (!status.ok()) {
      return Fail(session, status);
    }
    FillMap(map, out_map);
    const std::size_t required = map.path.size() + 1;
    if (path_buf == nullptr) {
      *inout_path_len = static_cast<tdbg_size_t>(required);
      return TDBG_OK;
    }
    if (*inout_path_len < required) {
      *inout_path_len = static_cast<tdbg_size_t>(required);
      return TDBG_ERR_BUFFER_TOO_SMALL;
    }
    std::memcpy(path_buf, map.path.data(), map.path.size());
    path_buf[map.path.size()] = '\0';
    *inout_path_len = static_cast<tdbg_size_t>(required);
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_resolve_symbol(tdbg_session* session, const char* name,
                                                    tdbg_u64* out_address) {
  if (session == nullptr || name == nullptr || out_address == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    const std::size_t length = std::strlen(name);
    if (length == 0 || length > kMaxSymbolBytes) {
      return TDBG_ERR_INVALID_ARGUMENT;
    }
    *out_address = 0;
    std::uint64_t address = 0;
    tinydbg::Status status =
        SessionFrom(session)->ResolveSymbol(std::string_view(name, length), &address);
    if (!status.ok()) {
      return Fail(session, status);
    }
    *out_address = address;
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_disassemble(tdbg_session* session, tdbg_u64 address,
                                                 tdbg_size_t max_instructions, tdbg_insn* out,
                                                 tdbg_size_t* inout_count) {
  if (session == nullptr || out == nullptr || inout_count == nullptr || max_instructions == 0 ||
      max_instructions > TDBG_MAX_DISASSEMBLE_INSTRUCTIONS || *inout_count == 0) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  const std::size_t capacity = static_cast<std::size_t>(*inout_count);
  const std::size_t limit =
      std::min<std::size_t>(capacity, static_cast<std::size_t>(max_instructions));
  for (std::size_t index = 0; index < limit; ++index) {
    if (out[index].struct_size < sizeof(tdbg_insn)) {
      return TDBG_ERR_INVALID_ARGUMENT;
    }
  }

  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    std::vector<tinydbg::Instruction> instructions;
    tinydbg::Status status = SessionFrom(session)->Disassemble(address, limit, &instructions);
    if (!status.ok()) {
      *inout_count = 0;
      return Fail(session, status);
    }
    const std::size_t decoded = std::min(instructions.size(), limit);
    for (std::size_t index = 0; index < decoded; ++index) {
      const tinydbg::Instruction& source = instructions[index];
      tdbg_insn& destination = out[index];
      destination.address = source.address;
      destination.size = source.size;
      destination.flags = 0;
      std::memset(destination.bytes, 0, sizeof(destination.bytes));
      std::memcpy(destination.bytes, source.bytes.data(),
                  std::min<std::size_t>(source.size, sizeof(destination.bytes)));
      const bool truncated_mnemonic =
          CopyFixedString(destination.mnemonic, sizeof(destination.mnemonic), source.mnemonic);
      const bool truncated_operands =
          CopyFixedString(destination.operands, sizeof(destination.operands), source.operands);
      if (truncated_mnemonic || truncated_operands) {
        destination.flags |= TDBG_INSN_FLAG_TRUNCATED;
      }
    }
    *inout_count = static_cast<tdbg_size_t>(decoded);
    return TDBG_OK;
  });
}

extern "C" TDBG_API tdbg_status tdbg_detach(tdbg_session* session) {
  if (session == nullptr) {
    return TDBG_ERR_INVALID_ARGUMENT;
  }
  return Guard(session, [&]() -> tdbg_status {
    tdbg_status owner = RequireOwner(session);
    if (owner != TDBG_OK) {
      return owner;
    }
    tinydbg::Status status = SessionFrom(session)->Detach();
    if (!status.ok()) {
      return Fail(session, status);
    }
    return TDBG_OK;
  });
}
