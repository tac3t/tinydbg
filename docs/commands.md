# Command-line interface and REPL

Binary: `tinydbg` (crate `tinydbg-cli`).

```text
tinydbg [--batch] [-ex <command>]... [--no-color] run [--] <program> [args...]
tinydbg [--batch] [-ex <command>]... [--no-color] attach <pid>
```

- `--batch` disables the prompt, executes every `-ex` in order, stops on the
  first error, and exits. Batch mode with zero `-ex` commands is a usage error.
- `-ex <command>` is parsed before clap as a compatibility alias for
  `--execute`/`-x`. It requires `--batch` in v0.1. Arguments after `--` are not
  rewritten.
- `--no-color` always wins. Color is used only on an interactive TTY with
  `NO_COLOR` unset. Batch output never contains ANSI color.
- Interactive mode requires stdin to be a TTY; use batch mode for scripts and
  CI.
- The top-level `--` separates the target program from its arguments.

Exit codes: `0` success, `1` command/runtime error, `2` CLI usage, `3`
ptrace/permission/target setup error, `4` internal, `5` target terminated by a
signal. A target's own nonzero exit status is printed but still yields 0.

## Addresses and symbols

Command arguments that accept an address accept:

- `0x`-prefixed hexadecimal (`0x401126`),
- decimal (`4198694`), or
- an exact main-executable ELF symbol name (`main`, `g_buffer`).

Symbol resolution is main-executable-only and rejects PIE (`ET_DYN`) targets in
v0.1 with an explicit unsupported error. Raw runtime addresses work for PIE
targets. Data and function symbols from the ELF symbol table are accepted;
DWARF and shared libraries are v0.2+.

Target-derived strings (map paths, error text, disassembly text) are escaped
before printing: `\\`, `\n`, `\r`, `\t`, control characters and bidi/zero-width
formatting characters become visible escape sequences.

## REPL grammar

```text
break <address|symbol>        b
continue                      c
stepi [n]                     si
regs                          info registers
x/<count><format><unit> <address>
disassemble [address] [count] disas
maps                          info proc mappings
detach
quit                          q | exit
help                          ?
```

Blank lines are ignored. Unknown commands and malformed arguments print
`error: ...` and keep the REPL alive. `quit` and `detach` end the REPL.

## Batch semantics

- Commands execute in the order given.
- The first error stops the batch and produces its exit code.
- `quit` ends the batch successfully; commands after it are not run.
- `detach` also ends the batch, because the session no longer has a target.
- If the target exits during a command, that command succeeds and later
  commands that need a stopped target fail with "no target is being
  debugged".
- If the target terminated by a signal and the batch otherwise completes, the
  process exits 5. If a later command errors, that command's error code wins.
- At batch end, a still-stopped spawned target is killed (and reaped); an
  attached target is detached. `--batch -ex 'b main' -ex c` is therefore a
  safe one-shot inspection command.

## Output contracts

These formats are stable for v0.1 and are what the tests assert.

### Breakpoints

```text
Breakpoint 1 at 0x401126
Breakpoint 1, 0x401126
Breakpoint at 0x401126          # hit address with no known CLI id (e.g. after exec)
```

Breakpoint ids are assigned by the core, nonzero and increasing per session.

### Continue events

```text
Process 1234 received signal SIGUSR1 (si_code 0).
Process 1234 received signal SIGSEGV (si_code 1). Fault address 0xdead0000.
Process 1234 exec'd a new image (ptrace event 5); breakpoints cleared.
Process 1234 exited with code 0.
Process 1234 terminated by signal SIGSEGV.
```

An unrecognized stop prints an error with signal, si_code, siginfo address,
and raw wait status; the session stays stopped and only detach/quit are useful.

### Step

`stepi` prints the new instruction pointer after each step:

```text
0x401127
```

If a signal or another breakpoint interrupts a step, its event is printed and
the remaining count is abandoned. If the target exits, the exit is printed.

### Registers

Registers print in a fixed order in rows of four, lower-case hex, padded to 16
digits:

```text
    rax=0x0000000000000000      rbx=0x0000000000000000      rcx=0x0000000000000000      rdx=0x0000000000000000
    rsi=0x0000000000000000      rdi=0x0000000000000000      rbp=0x00007ffd00000000      rsp=0x00007ffd00000000
    r8=0x0000000000000000       r9=0x0000000000000000       r10=0x0000000000000000      r11=0x0000000000000000
    r12=0x0000000000000000      r13=0x0000000000000000      r14=0x0000000000000000      r15=0x0000000000000000
    rip=0x0000000000401126      rflags=0x0000000000000246    cs=0x0000000000000033       ss=0x000000000000002b
    ds=0x0000000000000000       es=0x0000000000000000       fs=0x0000000000000000       gs=0x0000000000000000
    fs_base=0x00007f0000000000  gs_base=0x0000000000000000
```

The order is RAX, RBX, RCX, RDX, RSI, RDI, RBP, RSP, R8–R15, RIP, RFLAGS, CS,
SS, DS, ES, FS, GS, FS_BASE, GS_BASE.

### Examine memory

Grammar: `x/<count><format><unit> <address>` where:

- `count` is 1..4096,
- optional `format` is `x` (the only format in v0.1),
- `unit` is `b` (1), `h` (2), `w` (4), or `g` (8) bytes.

Both `x/16b 0x401000` and GDB-style `x/16xb 0x401000` are accepted. Byte
dumps print up to 16 bytes per line:

```text
0x401000: 48 89 e5 48 83 ec 10 01 02 03 04
```

Multi-byte units print up to 16 bytes worth per line, little-endian, with the
unit width as hex digits:

```text
0x401000: 0x0000000000000001 0x0000000000000002
```

A read that stops at an unmapped page prints the bytes obtained, emits a
`warning:` line with the byte count, and makes the command fail (exit 1 in
batch).

### Disassembly

```text
0x401126: 55 push rbp
0x401127: 48 89 e5 mov rbp, rsp
```

Bytes are lower-case hex, separated by spaces; mnemonic/operands are Capstone
Intel syntax. `disassemble` with no address uses RIP. The count defaults to 10
and is capped at 256. Zero decoded instructions is a command error.

### Maps

```text
0x400000-0x401000 r-xp 0x0 08:01 123456 /path/to/program
0x7ffd00000000-0x7ffd00021000 rw-p 0x0 00:00 0 [stack]
```

Fields: start-end (end exclusive), permissions (`rwxp`/`rwxs`), offset, device
major:minor, inode, optional escaped path. Anonymous mappings have no trailing
path.

### Detach and quit

```text
Detached from process 1234.
```

`quit` prints nothing. Session destruction after quit follows the cleanup
policy: spawned targets are killed, attached targets are detached.

## Startup output

There is no banner. In batch mode stdout contains only command results and
target output; errors go to stderr as `tinydbg: <escaped message>`. In the
REPL, command errors are `error: <escaped message>` and warnings are
`warning: ...`.

## Example batch script

```bash
tinydbg --batch \
  -ex 'b main' \
  -ex 'c' \
  -ex 'regs' \
  -ex 'x/4xb g_buffer' \
  -ex 'disas' \
  -ex 'si' \
  -ex 'maps' \
  run -- ./build/fixtures/breakpoint_target
```

## Known CLI limitations

- The target inherits stdin/stdout/stderr; an interactive target and the REPL
  share a terminal. Batch mode is the reliable path.
- If stdout is a closed pipe, the CLI restores the default SIGPIPE behavior
  and terminates by signal instead of panicking from a print macro.
- `-ex` without `--batch`, batch without `-ex`, and interactive mode without a
  TTY are usage errors.
- Ctrl-C while the target is running is v0.3. See the cleanup discussion in
  [ptrace.md](ptrace.md).
- No `delete`/`info breakpoints`, no signal-control command, no register
  writes, no TUI, and no JSON output in v0.1.
