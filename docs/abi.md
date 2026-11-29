# C ABI v1

Header: `core/include/tinydbg/tinydbg.h`. It is the source of truth. Rust
bindings in `crates/tinydbg-cli/src/ffi/bindings.rs` are generated from it with
`just bindings` and checked in; CI regenerates them and fails on a diff.

The ABI is **version 1** (`TDBG_ABI_VERSION`). It supports Linux x86-64 only.
Every symbol and type uses the `tdbg_` / `TDBG_` prefix. No C++ type,
exception, Rust type, callback, or errno value crosses this boundary.

## General rules

- Every function except `tdbg_abi_version()` and `tdbg_status_string()`
  returns a `tdbg_status`. No exception escapes; `abi.cpp` catches
  `std::exception` and unknown exceptions and maps them to
  `TDBG_ERR_INTERNAL`.
- Opaque `tdbg_session` is the only handle. A session is created, used, and
  destroyed once.
- String inputs are NUL-terminated UTF-8/byte strings owned by the caller and
  never retained. Output strings use caller-provided buffers with a
  `tdbg_size_t*` required-length in/out protocol where documented.
- Sizes are bytes; addresses are runtime virtual addresses.
- All output structs start with `tdbg_size_t struct_size`. The caller must set
  it to at least `sizeof(current struct)`. The core validates the minimum
  before writing so a future larger caller struct is safe and a stale smaller
  one is rejected with `TDBG_ERR_INVALID_ARGUMENT`. New fields may be appended
  in a later ABI version.
- The header deliberately defines its own fixed-width typedefs
  (`tdbg_u8/u16/u32/u64/i32/i64/size_t`) instead of including `<stdint.h>` so
  bindgen output is stable across hosts. On the supported target these are
  1/2/4/8/4/8/8 bytes; `abi.cpp` static-asserts both size and struct layouts.
- siginfo event fields are named `siginfo_code`, `siginfo_pid`, `siginfo_uid`,
  and `siginfo_addr`. The natural `si_*` spellings are object-like macros in
  `<signal.h>` on glibc/musl and would break C++ users of the header.

## Thread affinity

A session belongs to the thread that created it. All functions that take a
session check this and return `TDBG_ERR_WRONG_THREAD` on misuse.

`tdbg_session_destroy` is the sole exception: it is a last-resort cleanup path
and may be called from another thread after the owner has stopped using the
session. There is no internal locking.

## Status codes

| Value | Name | Meaning |
| --- | --- | --- |
| 0 | `TDBG_OK` | success |
| 1 | `TDBG_ERR_INVALID_ARGUMENT` | null/out-of-range/overflow/duplicate argument or struct size |
| 2 | `TDBG_ERR_INVALID_STATE` | operation invalid in the current session state |
| 3 | `TDBG_ERR_NOT_FOUND` | symbol/map/process/breakpoint absent |
| 4 | `TDBG_ERR_SYSCALL` | non-ptrace OS call failed |
| 5 | `TDBG_ERR_PTRACE` | ptrace operation failed |
| 6 | `TDBG_ERR_UNSUPPORTED` | feature explicitly unsupported (for example PIE symbols) |
| 7 | `TDBG_ERR_IO` | /proc, ELF, or other file I/O failed |
| 8 | `TDBG_ERR_PARSE` | malformed kernel-provided text (maps) |
| 9 | `TDBG_ERR_UNKNOWN_STOP` | stop could not be classified; event has raw data |
| 10 | `TDBG_ERR_INTERNAL` | bug or OOM; please report |
| 11 | `TDBG_ERR_MEMORY` | target memory inaccessible / partial write |
| 12 | `TDBG_ERR_BUFFER_TOO_SMALL` | output buffer too small; required length returned |
| 13 | `TDBG_ERR_PERMISSION` | kernel ptrace permission denial (Yama) |
| 14 | `TDBG_ERR_WRONG_THREAD` | session used from a non-owner thread |
| 15 | `TDBG_ERR_SPAWN` | fork/exec/setup of a new target failed |

`tdbg_status_string()` returns a static name for every listed value and never
NULL.

Detailed human-readable context is available via
`tdbg_last_error(session, buf, &len)`. Query the required capacity with
`buf == NULL`; the length includes the NUL. Messages are diagnostic, not a
machine format, and must be escaped before terminal display.

## Session functions

### `tdbg_session_create(tdbg_session** out)`

Creates a Created session. On failure `*out` is NULL. The caller owns the
handle.

### `tdbg_session_destroy(tdbg_session*)`

Restores breakpoints, detaches attached targets or kills spawned targets, reaps
children, frees the session, and is safe on NULL. Safe after errors and
idempotent with respect to the session object; the pointer is invalid
afterwards. Never throws.

### `tdbg_session_state(const tdbg_session*, tdbg_u32* out)`

Returns one of:

| Value | State |
| --- | --- |
| 0 | `TDBG_STATE_CREATED` |
| 1 | `TDBG_STATE_STOPPED` |
| 2 | `TDBG_STATE_RUNNING` |
| 3 | `TDBG_STATE_EXITED` |
| 4 | `TDBG_STATE_DETACHED` |
| 5 | `TDBG_STATE_ERROR` |

### `tdbg_session_pid(const tdbg_session*, tdbg_i32* out)`

Returns the target pid, or 0 before spawn/attach. The pid is retained after
exit/detach for reporting.

### `tdbg_spawn(tdbg_session*, const char* program, const char* const* argv)`

Valid only in Created. `program` is searched with `execvp` semantics; `argv`
is NULL-terminated and must include argv[0] (NULL `argv` means `{program}`).
The environment and standard fds are inherited. Argument count/length are
bounded.

The core uses the mandatory child sequence: fork → `PTRACE_TRACEME` →
`raise(SIGSTOP)` → `execvp`, with a close-on-exec errno pipe. It sets
`PTRACE_O_EXITKILL | PTRACE_O_TRACEEXEC`, waits for the exec event, and returns
Stopped at the entry point. The initial SIGSTOP/SIGTRAP are consumed. A
best-effort ELF header check rejects readable non-x86-64 executables with
`TDBG_ERR_UNSUPPORTED`. The target is killed if the debugger dies. Errors return `TDBG_ERR_SPAWN`,
`TDBG_ERR_PERMISSION`, or `TDBG_ERR_PTRACE` with context.

### `tdbg_attach(tdbg_session*, tdbg_i32 pid)`

Valid only in Created. Uses `PTRACE_ATTACH`, waits for the initial stop, and
returns Stopped. Same-user, x86-64 targets only; a readable non-x86-64
ELF is rejected with `TDBG_ERR_UNSUPPORTED` and detached. `EPERM` is reported as
`TDBG_ERR_PERMISSION` with the Yama/ptrace_scope explanation; the library does
not bypass kernel policy. Attaching to self is rejected.

### `tdbg_continue(tdbg_session*)` / `tdbg_step(tdbg_session*)`

Valid only in Stopped and not after an unknown stop. Continue resumes
execution; step resumes one instruction. Both set the state to Running and
must be followed by `tdbg_wait`. A pending signal-delivery stop is re-delivered
on the next resume. Continue at a software breakpoint transparently
single-steps over the original instruction. Step at a breakpoint reports that
single step as a Step event.

`ESRCH` while resuming is treated as the target disappearing; the following
wait synthesizes an Exited event rather than panicking.

### `tdbg_wait(tdbg_session*, tdbg_event* event)`

Valid only in Running; blocks until a user-visible stop/exit.

- Returns `TDBG_OK` with an event for breakpoint, step, signal, exec, other
  ptrace event, normal exit, or signaled exit. On exec the core re-checks that
  the new image is a readable x86-64 ELF; otherwise the session becomes Error
  and the call returns `TDBG_ERR_UNSUPPORTED`.
- Returns `TDBG_ERR_UNKNOWN_STOP` **and fills the event** (`kind =
  TDBG_EVENT_UNKNOWN`, raw_status and siginfo fields) when the stop cannot be
  classified. The state remains Stopped so the client can detach or destroy,
  but continue/step are rejected.
- On target exit the state becomes Exited and the child has been reaped.
- If the tracee vanishes (`ECHILD`/`ESRCH`), an Exited event with `exit_code =
  -1` is synthesized.

`tdbg_event` layout (ABI v1, 80 bytes):

| Offset | Field | Notes |
| --- | --- | --- |
| 0 | `struct_size` | required |
| 8 | `kind` | `TDBG_EVENT_*` |
| 12 | `ptrace_event` | `PTRACE_EVENT_*` for EXEC/PTRACE |
| 16 | `pid` | |
| 20 | `tid` | equals pid in v0.1 |
| 24 | `signal` | stop/terminating signal |
| 28 | `siginfo_code` | `siginfo_t.si_code` or 0 |
| 32 | `exit_code` | valid for EXITED |
| 36 | `siginfo_pid` | meaningful for SIGCHLD-like signals |
| 40 | `siginfo_uid` | |
| 44 | `raw_status` | raw `waitpid` status |
| 48 | `flags` | reserved, 0 |
| 52 | `reserved0` | reserved, 0 |
| 56 | `address` | breakpoint/watchpoint address |
| 64 | `siginfo_addr` | `siginfo_t.si_addr` where meaningful |
| 72 | `reserved1` | reserved, 0 |

Event kinds: NONE=0, BREAKPOINT=1, STEP=2, WATCHPOINT=3 (reserved for ABI
v2/v0.2), SIGNAL=4, EXEC=5, PTRACE=6, EXITED=7, SIGNALED=8, UNKNOWN=9.

## Breakpoints

### `tdbg_breakpoint_add(tdbg_session*, tdbg_u64 address, tdbg_u32 kind, tdbg_u32* out_id)`

Valid only in Stopped. `kind` must be `TDBG_BREAKPOINT_SOFTWARE` (1); other
kinds return UNSUPPORTED. The address must be canonical and inside an
executable mapping. Only one breakpoint per address is allowed. An address
whose original byte is already `0xCC` (int3) is rejected:
`TDBG_ERR_INVALID_ARGUMENT`, because a software breakpoint cannot single-step
over another int3 without re-trapping. `*out_id` is a nonzero session-unique
id; `out_id` may be NULL.

### `tdbg_breakpoint_remove(tdbg_session*, tdbg_u64 address)`

Restores the original byte and removes the entry. Absent address returns
`TDBG_ERR_NOT_FOUND`. Removing the breakpoint currently hit/stepped-over is
safe.

### `tdbg_breakpoint_remove_all(tdbg_session*)`

Restores every breakpoint. Entries whose restore fails are retained so cleanup
can retry; the first error is returned.

## Registers

### `tdbg_get_regs(tdbg_session*, tdbg_regs* out)`

Valid only in Stopped. `struct_size` must be at least `sizeof(tdbg_regs)`
(216 bytes). Registers are read with `PTRACE_GETREGS`. Field order is stable:
RAX, RBX, RCX, RDX, RSI, RDI, RBP, RSP, R8–R15, RIP, RFLAGS, CS, SS, DS, ES,
FS, GS, FS_BASE, GS_BASE, after `struct_size`. `rflags` is the target's
`eflags` from `user_regs_struct`.

## Memory

### `tdbg_read_memory(session, address, buffer, size, out_read)`

Valid only in Stopped. Rejects overflow/non-canonical ranges and sizes above
64 MiB. Prefers `process_vm_readv` and falls back to `PTRACE_PEEKDATA`. A
partial transfer returns `TDBG_OK` with `*out_read < size`; zero readable bytes
returns `TDBG_ERR_MEMORY`. `out_read` may be NULL only if a partial read is
acceptable; the core then reports a partial read as `TDBG_ERR_MEMORY`.

### `tdbg_write_memory(session, address, buffer, size, out_written)`

Valid only in Stopped. The entire range must lie inside one mapped target
region (validated against maps); writing read-only/executable mapped memory is
an explicit debugger operation. Prefers `process_vm_writev`, falling back to
ptrace read-modify-write. A partial write returns `TDBG_ERR_MEMORY` with
`*out_written` set. Zero-size writes succeed.

## Maps

Snapshot API, valid only in Stopped:

- `tdbg_maps_refresh()` re-reads `/proc/<pid>/maps`.
- `tdbg_maps_count(&count)` refreshes automatically if the snapshot is stale
  (a new stop invalidated it) and returns the entry count.
- `tdbg_maps_get(index, out_map, path_buf, &path_len)` fills map metadata and
  the path. With `path_buf == NULL`, it returns the required capacity in
  `*path_len` (including NUL). Otherwise `*path_len` is the capacity on entry;
  if too small, the required capacity is returned with
  `TDBG_ERR_BUFFER_TOO_SMALL`. `out_map->struct_size` must be at least
  `sizeof(tdbg_map_info)` (56 bytes). Paths are raw bytes; escape before
  display.

`tdbg_map_info` fields after `struct_size`: start, end (exclusive), offset,
inode, prot, device_major, device_minor, reserved0. `prot` bits:
`TDBG_MAP_READ`=1, WRITE=2, EXEC=4, SHARED=8. The parser accepts the legacy
vsyscall mapping above the normal canonical user range for display.

## Symbols

### `tdbg_resolve_symbol(session, name, out_address)`

Valid only in Stopped. Opens `/proc/<pid>/exe` and resolves an exact name from
`SHT_SYMTAB` first, then `SHT_DYNSYM`, accepting function, object, and NOTYPE
symbols. Only `ET_EXEC` (non-PIE) main executables are supported. `ET_DYN`
returns `TDBG_ERR_UNSUPPORTED` with the v0.3 load-bias explanation. Missing
names return `TDBG_ERR_NOT_FOUND`. The symbol table search is bounded at
2,000,000 entries; truncation is mentioned in the not-found message. No DWARF,
split debug info, shared-library symbols, or demangling in v0.1.

## Disassembly

### `tdbg_disassemble(session, address, max_instructions, out, &count)`

Valid only in Stopped. `max_instructions` is 1..256. On entry `*inout_count`
is the output capacity and must be at least 1; capacity beyond
`max_instructions` is ignored. Every used `out[i].struct_size` must be at least
`sizeof(tdbg_insn)` (232 bytes). Disassembles bytes read from target memory
with Capstone x86-64 in
Intel syntax. On entry `*count` is capacity; on success it is the number
decoded (possibly 0 for invalid bytes, which is not an error). Strings are
NUL-terminated; a value that does not fit sets `TDBG_INSN_FLAG_TRUNCATED`.
`bytes` is zero-padded and `size` is the real instruction length. The core does
not use objdump or the on-disk file.

`tdbg_insn` fields after `struct_size`: address, size, flags, bytes[16],
mnemonic[32], operands[160]. Constants `TDBG_MAX_INSN_BYTES`,
`TDBG_MNEMONIC_MAX`, `TDBG_OPERANDS_MAX`, `TDBG_INSN_FLAG_TRUNCATED`.

## Detach

### `tdbg_detach(tdbg_session*)`

Valid only in Stopped and only when the core knows it is safe to resume the
target. Restores all breakpoints, suppresses any pending signal, and calls
`PTRACE_DETACH`; state becomes Detached. The CLI treats detach as terminal for
the session. If a breakpoint restore or RIP rewind failed, this call returns
`TDBG_ERR_INVALID_STATE` and tells the caller to destroy the session instead
(cleanup will kill the attached target rather than detach corrupted code).

## Versioning

ABI v1 is frozen for v0.1. Additive functions/fields are allowed without a
version bump if they follow the struct-size and source-compatibility rules.
Removals, renames, layout changes, and semantic breaks require a soname/ABI
version bump, regenerated bindings, and a migration note. `tdbg_abi_version()`
returns 1. The Rust CLI calls `tdbg_abi_version()` before creating a session
and refuses to run against a core with a different version rather than
calling through a mismatched layout.
