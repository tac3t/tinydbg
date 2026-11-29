# ptrace mechanics, stops, and cleanup

This document records the correctness-critical behavior implemented by
`tracer_linux.cpp`, `session.cpp`, `breakpoints_software.cpp`, and
`memory.cpp`. Any change here needs an integration test and a cleanup check.

Target: Linux x86-64 user-space processes only. No kernel debugging, no
`PTRACE_SEIZE` yet, no multi-thread tracing in v0.1.

## Spawn sequence

1. Parent builds the NULL-terminated argv and a `pipe2(O_CLOEXEC)` error pipe
   **before** fork. No allocations, locks, C++ objects, or logging happen in
   the child.
2. Child: close the read end, `PTRACE_TRACEME`, `raise(SIGSTOP)`, `execvp`.
   If either ptrace/raise or exec fails, the child writes `errno` to the pipe
   with async-signal-safe `write()` and `_exit(127)`.
3. Parent waits for the initial SIGSTOP, sets
   `PTRACE_O_EXITKILL | PTRACE_O_TRACEEXEC`, and resumes.
4. Parent waits for the `PTRACE_EVENT_EXEC` stop. If the child exited instead,
   the parent reads the errno pipe and reports the exec failure. The error pipe
   is close-on-exec, so a successful exec closes the write end.
5. The session is Stopped at the entry point; the initial SIGSTOP and exec
   SIGTRAP are consumed and are not client events.

`PTRACE_O_EXITKILL` means a spawned target is killed if the debugger process
dies. It does not cover descendants the target creates before/after exec;
those are untraced (see multi-thread/fork below).

## Attach sequence

1. `PTRACE_ATTACH`, then `waitpid(pid, ..., __WALL)` (retry `EINTR`).
2. The initial SIGSTOP is consumed. No options are enabled for attached
   targets, so no EXITKILL.
3. `EPERM` is reported with a Yama/ptrace_scope explanation. tinydbg never
   asks the user to disable kernel security and never runs as root.
4. Attaching to self is rejected. Setuid/other-user targets are left to the
   kernel to reject.

## Wait loop

- `waitpid(pid, &status, __WALL)`, retrying only `EINTR`. No WNOHANG spin
  loops.
- `ECHILD`/`ESRCH` means the tracee disappeared: the session becomes Exited,
  synthesizes an Exited event with `exit_code = -1`, and does not retry.
- `WIFEXITED`/`WIFSIGNALED` are terminal; breakpoints are dropped (their old
  address space is gone) and the child is already reaped.
- A ptrace event is detected via `status >> 16` before checking the signal
  number. Only `PTRACE_EVENT_EXEC` is enabled in v0.1.
- An unexpected stop/status returns an internal error rather than being
  silently treated as a breakpoint.

## Stop classification

For a `WIFSTOPPED` status:

| Condition | Classification |
| --- | --- |
| `PTRACE_EVENT_EXEC` | Exec event; clear breakpoints/maps/symbol caches; stopped |
| other ptrace event | Ptrace event; replant a pending step-over first |
| SIGTRAP and RIP-1 matches a *planted* breakpoint | breakpoint hit |
| SIGTRAP `TRAP_TRACE` | single-step event |
| SIGTRAP `TRAP_BRKPT` with no planted bp | target's own int3 → signal-delivery stop for SIGTRAP |
| SIGTRAP `TRAP_HWBKPT` or `SI_KERNEL` with no match | unknown stop (hardware watchpoints are v0.2) |
| SIGTRAP with no siginfo / other unexpected code | unknown stop |
| any other signal | signal-delivery stop; pending signal recorded |

Matching RIP-1 against the planted-breakpoint table is the primary
classification because kernels differ on whether an int3 breakpoint reports
`TRAP_BRKPT` or `SI_KERNEL`. `PTRACE_GETSIGINFO` is used for refinement; an
`EINVAL` (no siginfo for some stops) is handled, not fatal.

An unknown stop fills the ABI event with `raw_status` and siginfo fields and
returns `TDBG_ERR_UNKNOWN_STOP`. The session stays Stopped so the client can
detach/destroy, but continue/step are refused (`unknown_stop_` guard).

## Signals

- A non-SIGTRAP signal-delivery stop is reported as a Signal event. The signal
  stays pending and is re-delivered by the next `continue`/`step`, so target
  signals are not swallowed.
- Breakpoint/step SIGTRAPs are suppressed (they are debugger-generated).
- Detach passes signal 0 to `PTRACE_DETACH`, suppressing a pending signal.
  This is deliberate: detaching at a fault must not unexpectedly kill the
  target. The tradeoff is documented rather than hidden.
- SIGSTOP/SIGTSTP-style group-stops are not fully modeled under
  `PTRACE_ATTACH` in v0.1. Continuing after a target-generated job-control
  stop can re-enter the group-stop. `PTRACE_SEIZE`/`LISTEN`-based interrupt
  handling is v0.3 work. Tests use SIGUSR1/SIGSEGV, not job-control signals.

## Software breakpoint stepping

State per breakpoint: `{address, original_byte, planted, id}` plus one
`step_over_bp_` optional address in the session.

### Hit

1. SIGTRAP stop, RIP-1 equals a planted breakpoint.
2. Write the original byte back (the breakpoint is now logically set but not
   planted).
3. Set RIP back to the breakpoint address.
4. Record `step_over_bp_`, clear the pending signal, report a Breakpoint event.

The client sees the real original instruction at RIP and in memory.

### Continue after a hit

1. `PTRACE_SINGLESTEP` executes the original instruction once.
2. Wait for the SIGTRAP `TRAP_TRACE` stop.
3. Re-write `0xCC` (replant), clear the step-over, then issue `PTRACE_CONT`.
4. The next user-visible stop (breakpoint/signal/exit) is reported.

If a different signal or a breakpoint at another address interrupts the
step-over, the core replants the old breakpoint first and reports that stop.
If `exec` happens during the step, the old address space (and breakpoints)
are dropped instead of replanting into the new image.

### Step at a hit

The same single-step is performed, but the resulting step stop is reported as
a Step event instead of being followed by a continue. `stepi` at an address
that has a planted breakpoint (but has not been hit) temporarily restores the
byte, single-steps, and replants, so the debugger does not "step onto" its own
int3.

### Failure handling

- Failure to restore the byte or rewind RIP marks the session Error and sets
  `unsafe_to_detach_`.
- Detach is refused in that state.
- Destroy retries restoration; if it still fails or the state is unsafe, an
  attached target is SIGKILLed rather than detached with a patched byte or a
  RIP past the int3.

## exec, forks, and threads

- `PTRACE_O_TRACEEXEC` is enabled. On a runtime exec, breakpoints, maps, and
  symbol caches are cleared, the new executable's ELF architecture is
  re-checked (a readable non-x86-64 image marks the session Error rather than
  mis-decoding it), and an Exec event is reported. A client must set new
  breakpoints for the new image.
- `PTRACE_O_TRACECLONE`/`TRACEFORK` are deliberately **not** enabled in v0.1.
  The target's other threads and forked children are not traced. Only the
  thread-group leader is waited on. Multi-thread support is v0.3.
- Spawned-target cleanup kills the thread group leader with SIGKILL; all its
  threads die with the process.

## Detach and destroy policy

| Situation | Action |
| --- | --- |
| clean `detach`, Stopped, safe | restore all breakpoints, `PTRACE_DETACH(0)` |
| destroy spawned target, alive | SIGKILL + reap |
| destroy attached target, Stopped | restore all, detach; kill if unsafe |
| destroy attached target, Running | SIGSTOP + wait, undo a discovered int3 hit, restore, detach; kill on failure |
| target already exited | no-op; child already reaped |
| wrong thread destroy | cleanup still attempted (last resort only) |

`KillAndReap` ignores `ESRCH`/`ECHILD` and never spins. `tdbg_session_destroy`
is noexcept at the ABI boundary.

## Crash and Ctrl-C limitations (v0.1)

- The CLI does not install a SIGINT handler while waiting for the target
  (Ctrl-C interrupt is v0.3). If the CLI is killed by SIGINT:
  - a spawned target is killed by `PTRACE_O_EXITKILL`;
  - an attached target has no EXITKILL. The kernel detaches the tracer, but a
    breakpoint byte or an unreaped stop may remain. This is the documented
    **attached-target crash limitation**. Detach or quit before interrupting.
- The integration test asserts that SIGINT leaves no stopped/zombie target for
  the spawned case.
- If the debugger itself crashes (SIGSEGV/SIGKILL), spawned targets are killed
  by the kernel; attached targets may be left patched. No recovery daemon is
  used.

## Kernel quirks covered

- SIGTRAP classification checks the planted table because `si_code` may be
  `SI_KERNEL` rather than `TRAP_BRKPT` for int3.
- `TRAP_TRACE` identifies single-step stops.
- `PTRACE_PEEKDATA` returns `-1` for a valid word of all ones; `errno` is
  cleared and checked, never the return value alone.
- `process_vm_readv` may return a short count at a page boundary; that is
  surfaced as a partial read, with a ptrace fallback to try the remainder.
- `PTRACE_CONT`/`SINGLESTEP`/`DETACH` can fail with `ESRCH`; that is treated
  as target disappearance, not an internal error.
- Setting a software breakpoint on a byte that is already `0xCC` is rejected:
  the step-over would execute another int3 and re-enter the breakpoint.
- Destroying an attached target while it is Running (a client that skipped
  `tdbg_wait`) is best-effort: it uses SIGSTOP, decodes an uncovered int3
  breakpoint stop before detaching, and falls back to killing on failure.
  Stop-signal/group-stop corner cases remain v0.3 work.
- Legacy vsyscall mappings appear above the normal user range and are kept in
  maps output, but breakpoint/memory target-address validation rejects
  non-canonical user addresses before calling ptrace.
