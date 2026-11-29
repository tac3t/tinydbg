# Architecture

`tinydbg` is split into a C++20 debugger core (`libtinydbg`) and a Rust CLI
(`tinydbg-cli`) that is a client of the C ABI. The core owns every privileged
operation and all debugger state; the CLI parses commands and formats output.

```text
┌──────────────────────────── Rust process ────────────────────────────┐
│ clap CLI / rustyline REPL                                             │
│   commands/parse.rs   commands/execute.rs   output.rs                │
│                         │                                            │
│                    safe Session wrapper (session.rs, !Send/!Sync)     │
│                         │                                            │
│                  ffi.rs (only unsafe module)                         │
└─────────────────────────┼────────────────────────────────────────────┘
                          │ tdbg_* C ABI (version 1)
┌─────────────────────────┼────────────────────────────────────────────┐
│ core/src/abi.cpp        │  exception-proof marshalling, ABI checks   │
│                         ▼                                            │
│ session.cpp        state machine, events, breakpoint step-over       │
│ tracer_linux.cpp   fork/exec, attach, ptrace, waitpid, detach        │
│ memory.cpp         process_vm_* + PTRACE_PEEKDATA/POKEDATA fallback  │
│ maps_linux.cpp     /proc/<pid>/maps parser and snapshot              │
│ registers_x86_64   PTRACE_GETREGS/SETREGS and register conversion    │
│ breakpoints_sw     original-byte bookkeeping, patch/restore          │
│ symbols_elf.cpp    main-executable ELF symbol table (ET_EXEC)        │
│ disasm_capstone    target-memory disassembly                         │
│ error.cpp          status/result types                               │
└──────────────────────────────────────────────────────────────────────┘
                          │ ptrace(2), /proc, process_vm_*(2)
                          ▼
                    Linux x86-64 tracee
```

Not implemented in v0.1 (and therefore not scaffolded): hardware watchpoints,
DWARF line tables, backtraces, PIE load bias, multi-thread support. Their
modules arrive with their milestones.

## Ownership and thread affinity

- The core session owns the tracee, breakpoint table, maps snapshot, symbol
  cache, and all cleanup responsibility.
- `tdbg_session_create` creates one session. One session traces at most one
  target and may spawn or attach only once.
- A session must be used from the thread that created it. The C ABI enforces
  this with a thread-id check (`TDBG_ERR_WRONG_THREAD`) except for
  `tdbg_session_destroy`, which is the last-resort cleanup path.
- The Rust `Session` is `!Send`/`!Sync` by construction (`PhantomData<*mut
  ()>`) and calls `tdbg_session_destroy` from `Drop`.
- No callbacks exist in ABI v1. The CLI polls `tdbg_wait` after
  `tdbg_continue`/`tdbg_step`.

## Session state machine

```text
                 spawn()/attach()
Created ─────────────────────────────▶ Stopped
                                          │  continue()/step()
                                          ▼
                                       Running
                                          │  wait(): breakpoint/step/signal/
                                          │          exec/ptrace event
                                          ▼
                                       Stopped
Running ── wait(): exit/signaled ────▶ Exited
Stopped ── detach() ─────────────────▶ Detached
any ────── unrecoverable error ──────▶ Error
```

Rules enforced by the core:

- `spawn`/`attach` only in Created.
- `continue`/`step` only in Stopped (and not after an unrecognized stop).
- `wait` only in Running.
- registers, memory, maps, symbols, disassembly, and breakpoint mutation only
  in Stopped.
- detach only in Stopped, and only when the target is safe to resume.
- An error never leaves the core guessing: it returns a status. `destroy` is
  valid from every state and is idempotent.

`tdbg_wait` returns a structured event. Unknown stop reasons are not silently
treated as normal stops: the event is still filled with raw `waitpid` and
siginfo data, `TDBG_ERR_UNKNOWN_STOP` is returned, the session stays Stopped
so the client can detach, and continue/step are refused until then.

## Event flow

1. `tdbg_continue` or `tdbg_step` issues `PTRACE_CONT` / `PTRACE_SINGLESTEP`
   and moves the session to Running.
2. `tdbg_wait` blocks in `waitpid(pid, ..., __WALL)`, retrying `EINTR`.
3. The stop is decoded: exit, signaled exit, ptrace event (exec), SIGTRAP
   classification, or signal-delivery-stop.
4. Breakpoint hits are handled inside the core: the original byte is restored,
   RIP is rewound by one, a pending step-over is recorded, and a Breakpoint
   event is returned.
5. Downstream events/state are exposed through ABI v1.

`tdbg_continue` after a breakpoint transparently single-steps over the
original instruction, reinserts the `0xCC`, and then continues. `tdbg_step` at
a breakpoint reports that single step as a Step event. See
[ptrace.md](ptrace.md) for the state machine details.

## Breakpoints

`BreakpointTable` stores `{address, original byte, planted flag, id}`. Adding
reserves bookkeeping before patching the target so an allocation failure
cannot leave an unowned `0xCC`. Only one breakpoint per address is allowed.
Before insertion, the session validates the address against the current maps
and requires an executable mapping. Removal restores the byte; detach and
destroy restore all breakpoints.

PIE main executables are rejected for symbol resolution in v0.1 because the
runtime load bias is not modeled. A raw runtime address can still be used for
a breakpoint. v0.3 will add load-bias support.

## Caches and invalidation

- `/proc/<pid>/maps` is snapshotted per stop and marked dirty whenever the
  target stops. exec clears it.
- The main-executable symbol resolver caches parsed ELF symbols after the first
  lookup. spawn/attach/exec invalidate it. Missing debug info is not a failure
  for symbol-table lookups.
- Disassembly always reads target memory; there is no code cache, so debugger
  patches are reflected.

## Cleanup

`tdbg_session_destroy` calls a noexcept core cleanup:

- a spawned target that is still alive is killed with SIGKILL and reaped;
- an attached target is stopped if necessary, all breakpoints are restored,
  and it is detached;
- if a restore or RIP rewind failed (unsafe to detach), an attached target is
  killed instead of being left with corrupted code;
- `PTRACE_O_EXITKILL` protects spawned targets if the debugger process dies
  without calling destroy.

The Rust `Drop` path ignores the destroy status but the C function still
performs cleanup; the CLI never calls `std::process::exit` once a session
exists, so Rust drops (and therefore cleanup) run on normal return paths.
