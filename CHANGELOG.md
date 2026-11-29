# Changelog

All notable changes to this project are documented here. The format follows
Keep a Changelog and the project uses Semantic Versioning for the CLI; the C
ABI has its own version (`TDBG_ABI_VERSION`).

## [0.1.0] - 2026-11-29

### Added

- C++20 `libtinydbg` core with a versioned C ABI (`tdbg_*`, ABI v1):
  sessions, spawn/attach, wait events, software breakpoints, registers,
  memory read/write, `/proc/<pid>/maps`, main-executable ELF symbol lookup,
  and Capstone disassembly.
- Rust `tinydbg-cli` with clap parsing and a rustyline REPL; supports
  `run`, `attach`, batch `-ex` commands, stable exit codes, and escaped
  target-derived output.
- Spawn safety: errno pipe across exec, `PTRACE_O_EXITKILL`, exec event
  handling, cleanup of spawned targets, and best-effort x86-64 ELF
  architecture checks on spawn/attach/runtime exec.
- Breakpoint step-over state machine (rewind RIP, restore original byte,
  single-step, replant) that also works for `stepi` at a breakpoint and
  handles signals/exec during step-over.
- Attached-target cleanup that restores breakpoints, detaches, and refuses
  unsafe detach after a restore/rewind failure (kills instead of corrupting).
- `justfile`, CMake install + `tinydbg.pc`, generated and checked-in bindgen
  bindings, doctest unit/integration tests, Rust batch/cleanup tests, fixtures,
  GitHub Actions CI, sanitizer build option.
- Documentation: architecture, ABI, commands, ptrace behavior, testing,
  security policy, third-party notices.

### Security

- Target-derived strings (map paths, errors, disassembly text) are escaped
  before terminal output.
- No telemetry, network calls, root requirement, or Yama bypass.
- Attach errors explain the kernel permission cause without suggesting global
  security changes.

### Known limitations

- PIE/ASLR load bias (symbol resolution rejects PIE; raw addresses work).
- No multi-thread tracing, DWARF lines/backtraces, hardware watchpoints, or
  demangling in v0.1.
- Ctrl-C while running is v0.3; spawned targets use EXITKILL, attached targets
  have the documented crash limitation.
- Attach is same-user only and may be blocked by Yama.
