/*
 * tinydbg C ABI
 *
 * This header is the source of truth for the boundary between the C++ core
 * (libtinydbg) and the Rust CLI (tinydbg-cli).  Rules:
 *
 *   - Every symbol and type is prefixed with tdbg_ / TDBG_.
 *   - Only opaque handles cross the boundary; C++ classes never do.
 *   - No C++ type, exception, or Rust type crosses this boundary.
 *   - Every function returns a tdbg_status except tdbg_abi_version() and
 *     tdbg_status_string(), and never lets an exception escape.
 *   - Output structs carry a leading struct_size field.  Callers must set it
 *     to sizeof(their struct); the core requires struct_size >= sizeof(the
 *     current core struct) before writing.  New fields may be appended in a
 *     future ABI version; the leading size makes that process explicit.
 *   - All sizes are in bytes.  All addresses are runtime virtual addresses.
 *   - This ABI supports Linux x86-64 only in v0.x.
 *
 * Thread affinity: a tdbg_session is created on one thread and must be used
 * from that thread.  tdbg_session_destroy() is the only exception: it is a
 * last-resort cleanup path and may be called from another thread after the
 * owner thread has stopped using the session.
 *
 * Ownership: the library never retains pointers passed in by the caller.
 * Strings returned through caller-provided buffers are owned by the caller.
 * tdbg_status_string() returns a static string that must not be freed.
 */

#ifndef TINYDBG_TINYDBG_H_
#define TINYDBG_TINYDBG_H_

#if defined(__GNUC__) || defined(__clang__)
#define TDBG_API __attribute__((visibility("default")))
#else
#define TDBG_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------- */
/* Version                                                                   */
/* ------------------------------------------------------------------------- */

/* Bumped only for breaking changes.  Additive changes do not bump it. */
#define TDBG_ABI_VERSION 1

TDBG_API unsigned int tdbg_abi_version(void);

/* ------------------------------------------------------------------------- */
/* Fixed-width types                                                         */
/*                                                                            */
/* We deliberately avoid <stdint.h>/<stddef.h> in the ABI header so that     */
/* generated bindings are identical across hosts.  On the supported target   */
/* (Linux x86-64) these are exactly 8/4/2/1 bytes.                           */
/* ------------------------------------------------------------------------- */

typedef unsigned char tdbg_u8;
typedef unsigned short tdbg_u16;
typedef unsigned int tdbg_u32;
typedef unsigned long long tdbg_u64;
typedef signed int tdbg_i32;
typedef signed long long tdbg_i64;
typedef unsigned long long tdbg_size_t;

/* ------------------------------------------------------------------------- */
/* Status codes                                                              */
/* ------------------------------------------------------------------------- */

typedef enum tdbg_status {
  TDBG_OK = 0,
  TDBG_ERR_INVALID_ARGUMENT = 1,
  TDBG_ERR_INVALID_STATE = 2,
  TDBG_ERR_NOT_FOUND = 3,
  TDBG_ERR_SYSCALL = 4,
  TDBG_ERR_PTRACE = 5,
  TDBG_ERR_UNSUPPORTED = 6,
  TDBG_ERR_IO = 7,
  TDBG_ERR_PARSE = 8,
  /* A stop reason the core does not understand.  tdbg_wait fills the event
   * with raw waitpid/siginfo data and returns this status. */
  TDBG_ERR_UNKNOWN_STOP = 9,
  TDBG_ERR_INTERNAL = 10,
  TDBG_ERR_MEMORY = 11,
  TDBG_ERR_BUFFER_TOO_SMALL = 12,
  TDBG_ERR_PERMISSION = 13,
  TDBG_ERR_WRONG_THREAD = 14,
  TDBG_ERR_SPAWN = 15
} tdbg_status;

/* Returns a static, human-readable name for a status code.  Never NULL. */
TDBG_API const char* tdbg_status_string(tdbg_status status);

/* ------------------------------------------------------------------------- */
/* Session                                                                   */
/* ------------------------------------------------------------------------- */

typedef struct tdbg_session tdbg_session;

typedef enum tdbg_state {
  TDBG_STATE_CREATED = 0,
  TDBG_STATE_STOPPED = 1,
  TDBG_STATE_RUNNING = 2,
  TDBG_STATE_EXITED = 3,
  TDBG_STATE_DETACHED = 4,
  TDBG_STATE_ERROR = 5
} tdbg_state;

/* Creates an empty session in TDBG_STATE_CREATED.  On success the caller owns
 * the handle and must eventually call tdbg_session_destroy() (normally from
 * the creating thread; destroy is the documented last-resort exception).  On
 * failure *out_session is set to NULL when out_session is not NULL. */
TDBG_API tdbg_status tdbg_session_create(tdbg_session** out_session);

/* Restores breakpoints, detaches or kills the tracee, reaps a spawned child,
 * and frees the session.  Safe on NULL (no-op) and safe after errors.  Never
 * throws.  After this call the pointer is invalid.
 *
 * Policy: a target spawned by tdbg_spawn() is killed if it is still alive; a
 * target attached with tdbg_attach() is detached.  If a breakpoint cannot be
 * restored while detaching an attached target, the core kills the target
 * rather than detaching corrupted code; this is documented in docs/ptrace.md.
 *
 * This is the only function that may be called from a thread other than the
 * one that created the session, and only as a last resort. */
TDBG_API tdbg_status tdbg_session_destroy(tdbg_session* session);

/* *out_state receives a tdbg_state value.  Valid on any live session. */
TDBG_API tdbg_status tdbg_session_state(const tdbg_session* session, tdbg_u32* out_state);

/* *out_pid receives the target pid, or 0 when the session has never had a
 * target.  The pid is retained after exit/detach for reporting. */
TDBG_API tdbg_status tdbg_session_pid(const tdbg_session* session, tdbg_i32* out_pid);

/* Copies the last error message produced by this session.
 *
 * If buf == NULL: stores the required capacity (including NUL) in *len and
 * returns TDBG_OK.  Otherwise *len is the capacity of buf on entry.  If it is
 * too small, *len is set to the required capacity and
 * TDBG_ERR_BUFFER_TOO_SMALL is returned.  On success *len is the number of
 * bytes written including the NUL.  The message is best-effort context, not a
 * stable machine format; escape it before printing. */
TDBG_API tdbg_status tdbg_last_error(const tdbg_session* session, char* buf, tdbg_size_t* len);

/* Starts program under the debugger.  program is looked up with execvp()
 * semantics.  argv is a NULL-terminated array of argument strings and must
 * include argv[0] (it is conventional to pass program as argv[0]); argv may
 * be NULL, in which case program is used as the only argument.  The
 * environment and stdio fds are inherited.
 *
 * On success the session is TDBG_STATE_STOPPED at the initial exec stop, and
 * the target is protected by PTRACE_O_EXITKILL.  Valid only in
 * TDBG_STATE_CREATED.  The initial SIGSTOP and exec SIGTRAP are consumed and
 * are not reported to the client.  A best-effort ELF header check rejects a
 * readable non-x86-64 executable with TDBG_ERR_UNSUPPORTED (the spawned child
 * is killed and reaped). */
TDBG_API tdbg_status tdbg_spawn(tdbg_session* session, const char* program,
                                const char* const* argv);

/* Attaches to an existing process.  Same-user processes only; no privilege
 * escalation.  On success the session is TDBG_STATE_STOPPED and the initial
 * SIGSTOP has been consumed.  If the kernel refuses with EPERM, the error
 * message mentions Yama/ptrace_scope.  A readable non-x86-64 executable is
 * rejected with TDBG_ERR_UNSUPPORTED and the target is detached.  Valid only
 * in TDBG_STATE_CREATED. */
TDBG_API tdbg_status tdbg_attach(tdbg_session* session, tdbg_i32 pid);

/* Resumes the target.  The session must be TDBG_STATE_STOPPED; on success it
 * becomes TDBG_STATE_RUNNING and the client must call tdbg_wait().  If the
 * target was previously stopped on a signal-delivery-stop, that signal is
 * re-delivered.  If the target is stopped on a software breakpoint, the core
 * transparently single-steps over the original instruction before resuming.
 * Not valid after an unknown stop; detach or destroy instead. */
TDBG_API tdbg_status tdbg_continue(tdbg_session* session);

/* Executes one instruction.  Same state rules as tdbg_continue().  When the
 * target is stopped on a breakpoint, the original instruction is executed and
 * the resulting single-step stop is reported as TDBG_EVENT_STEP. */
TDBG_API tdbg_status tdbg_step(tdbg_session* session);

/* ------------------------------------------------------------------------- */
/* Events                                                                    */
/* ------------------------------------------------------------------------- */

typedef enum tdbg_event_kind {
  TDBG_EVENT_NONE = 0,
  TDBG_EVENT_BREAKPOINT = 1,
  TDBG_EVENT_STEP = 2,
  TDBG_EVENT_WATCHPOINT = 3, /* reserved for v0.2 */
  TDBG_EVENT_SIGNAL = 4,
  TDBG_EVENT_EXEC = 5,
  TDBG_EVENT_PTRACE = 6,
  TDBG_EVENT_EXITED = 7,
  TDBG_EVENT_SIGNALED = 8,
  TDBG_EVENT_UNKNOWN = 9
} tdbg_event_kind;

typedef struct tdbg_event {
  tdbg_size_t struct_size;

  tdbg_u32 kind;         /* tdbg_event_kind */
  tdbg_u32 ptrace_event; /* PTRACE_EVENT_* for TDBG_EVENT_EXEC/PTRACE */
  tdbg_i32 pid;
  tdbg_i32 tid;
  tdbg_i32 signal; /* stop signal, or terminating signal for SIGNALED */
  /* These four fields intentionally are not named si_code/si_pid/si_uid/
   * si_addr: those names are object-like macros in <signal.h> on glibc and
   * musl, which would make the struct unusable from C++ translation units
   * that include <signal.h>.  Values mirror siginfo_t. */
  tdbg_i32 siginfo_code; /* siginfo.si_code, or 0 when unavailable */
  tdbg_i32 exit_code;    /* valid for TDBG_EVENT_EXITED */
  tdbg_i32 siginfo_pid;  /* siginfo.si_pid, meaningful for SIGCHLD stops */
  tdbg_u32 siginfo_uid;  /* siginfo.si_uid */
  tdbg_i32 raw_status;   /* raw waitpid status from waitpid(2) */
  tdbg_u32 flags;        /* reserved, always 0 in ABI v1 */
  tdbg_i32 reserved0;    /* reserved, always 0 in ABI v1 */
  tdbg_u64 address;      /* breakpoint/watchpoint address where meaningful */
  tdbg_u64 siginfo_addr; /* siginfo.si_addr where meaningful */
  tdbg_u64 reserved1;    /* reserved, always 0 in ABI v1 */
} tdbg_event;

/* Blocks until a user-visible stop, exit, or error.  Valid only in
 * TDBG_STATE_RUNNING.  On a normal event the session becomes STOPPED (or
 * EXITED) and TDBG_OK is returned with *out_event filled.
 *
 * If the stop cannot be classified, TDBG_ERR_UNKNOWN_STOP is returned and
 * *out_event is filled with kind TDBG_EVENT_UNKNOWN plus the raw status and
 * siginfo fields.  The session remains STOPPED so the client can detach or
 * destroy it, but continue/step are rejected until then. */
TDBG_API tdbg_status tdbg_wait(tdbg_session* session, tdbg_event* out_event);

/* ------------------------------------------------------------------------- */
/* Breakpoints                                                               */
/* ------------------------------------------------------------------------- */

typedef enum tdbg_breakpoint_kind {
  TDBG_BREAKPOINT_SOFTWARE = 1
  /* Hardware breakpoints are reserved for ABI v2 (milestone v0.2). */
} tdbg_breakpoint_kind;

/* Inserts a breakpoint at a runtime address.  The address must be in an
 * executable mapping.  Only one breakpoint per address is allowed.  The
 * target must be TDBG_STATE_STOPPED.  *out_id receives a session-unique,
 * nonzero identifier; out_id may be NULL if the caller does not need it.
 *
 * PIE/ASLR targets are rejected with TDBG_ERR_UNSUPPORTED when resolving
 * symbols, but raw runtime addresses are accepted. */
TDBG_API tdbg_status tdbg_breakpoint_add(tdbg_session* session, tdbg_u64 address, tdbg_u32 kind,
                                         tdbg_u32* out_id);

/* Restores the original byte and removes the breakpoint.  Removing an address
 * that has no breakpoint returns TDBG_ERR_NOT_FOUND. */
TDBG_API tdbg_status tdbg_breakpoint_remove(tdbg_session* session, tdbg_u64 address);

/* Removes all breakpoints and restores their bytes. */
TDBG_API tdbg_status tdbg_breakpoint_remove_all(tdbg_session* session);

/* ------------------------------------------------------------------------- */
/* Registers                                                                 */
/* ------------------------------------------------------------------------- */

typedef struct tdbg_regs {
  tdbg_size_t struct_size;
  tdbg_u64 rax, rbx, rcx, rdx, rsi, rdi, rbp, rsp;
  tdbg_u64 r8, r9, r10, r11, r12, r13, r14, r15;
  tdbg_u64 rip, rflags;
  tdbg_u64 cs, ss, ds, es, fs, gs; /* segment selectors */
  tdbg_u64 fs_base, gs_base;
} tdbg_regs;

/* Reads the target's general-purpose and segment registers.  Valid only in
 * TDBG_STATE_STOPPED.  struct_size must be >= sizeof(tdbg_regs). */
TDBG_API tdbg_status tdbg_get_regs(tdbg_session* session, tdbg_regs* out_regs);

/* ------------------------------------------------------------------------- */
/* Memory                                                                    */
/* ------------------------------------------------------------------------- */

/* Reads up to size bytes from the target.  Address+size overflow is rejected.
 * May return TDBG_OK with *out_read < size when the read crosses into an
 * unmapped page; *out_read == 0 with TDBG_ERR_MEMORY means nothing could be
 * read.  buffer must be non-NULL when size > 0.  out_read may be NULL, but
 * then a partial read is reported as TDBG_ERR_MEMORY.
 *
 * Reads are performed with process_vm_readv(2), falling back to
 * PTRACE_PEEKDATA.  Valid only in TDBG_STATE_STOPPED. */
TDBG_API tdbg_status tdbg_read_memory(tdbg_session* session, tdbg_u64 address, void* buffer,
                                      tdbg_size_t size, tdbg_size_t* out_read);

/* Writes size bytes into the target.  The whole range must lie inside mapped
 * memory of the target (validated against /proc/<pid>/maps).  A partial write
 * returns TDBG_ERR_MEMORY with *out_written set to the number of bytes
 * written.  This is an explicit debugger operation: it may write read-only or
 * executable memory.  Valid only in TDBG_STATE_STOPPED. */
TDBG_API tdbg_status tdbg_write_memory(tdbg_session* session, tdbg_u64 address, const void* buffer,
                                       tdbg_size_t size, tdbg_size_t* out_written);

/* ------------------------------------------------------------------------- */
/* Maps                                                                      */
/* ------------------------------------------------------------------------- */

#define TDBG_MAP_READ 1u
#define TDBG_MAP_WRITE 2u
#define TDBG_MAP_EXEC 4u
#define TDBG_MAP_SHARED 8u

typedef struct tdbg_map_info {
  tdbg_size_t struct_size;
  tdbg_u64 start;
  tdbg_u64 end; /* exclusive */
  tdbg_u64 offset;
  tdbg_u64 inode;
  tdbg_u32 prot; /* TDBG_MAP_* bitmask */
  tdbg_u32 device_major;
  tdbg_u32 device_minor;
  tdbg_u32 reserved0;
} tdbg_map_info;

/* Re-reads /proc/<pid>/maps into the session snapshot.  Valid only in
 * TDBG_STATE_STOPPED.  The snapshot is also refreshed automatically when it
 * is stale (a new stop occurred). */
TDBG_API tdbg_status tdbg_maps_refresh(tdbg_session* session);

/* *out_count receives the number of entries in the current snapshot.  If the
 * snapshot is stale it is refreshed first.  Requires TDBG_STATE_STOPPED. */
TDBG_API tdbg_status tdbg_maps_count(tdbg_session* session, tdbg_size_t* out_count);

/* Copies map entry `index` into *out_map and its path into path_buf.
 *
 * path_buf may be NULL to query the required capacity.  On entry
 * *inout_path_len is the capacity of path_buf (including NUL) when path_buf
 * is not NULL.  On return it is the required capacity including NUL; if the
 * buffer was too small, TDBG_ERR_BUFFER_TOO_SMALL is returned.  An anonymous
 * mapping has a required capacity of 1 (a single NUL). */
TDBG_API tdbg_status tdbg_maps_get(tdbg_session* session, tdbg_size_t index, tdbg_map_info* out_map,
                                   char* path_buf, tdbg_size_t* inout_path_len);

/* ------------------------------------------------------------------------- */
/* Symbols                                                                   */
/* ------------------------------------------------------------------------- */

/* Resolves an exact symbol name in the target's main executable to a runtime
 * address.  v0.1 uses the ELF symbol table and requires a non-PIE executable
 * (ET_EXEC); PIE/shared-object symbols return TDBG_ERR_UNSUPPORTED.  Missing
 * debug info is not an error for symbol-table lookups; an absent name returns
 * TDBG_ERR_NOT_FOUND.  Valid only in TDBG_STATE_STOPPED. */
TDBG_API tdbg_status tdbg_resolve_symbol(tdbg_session* session, const char* name,
                                         tdbg_u64* out_address);

/* ------------------------------------------------------------------------- */
/* Disassembly                                                               */
/* ------------------------------------------------------------------------- */

#define TDBG_MAX_INSN_BYTES 16
#define TDBG_MNEMONIC_MAX 32
#define TDBG_OPERANDS_MAX 160
#define TDBG_MAX_DISASSEMBLE_INSTRUCTIONS 256

#define TDBG_INSN_FLAG_TRUNCATED 1u

typedef struct tdbg_insn {
  tdbg_size_t struct_size;
  tdbg_u64 address;
  tdbg_u32 size;  /* instruction length in bytes, 1..15 */
  tdbg_u32 flags; /* TDBG_INSN_FLAG_* */
  tdbg_u8 bytes[TDBG_MAX_INSN_BYTES];
  char mnemonic[TDBG_MNEMONIC_MAX];
  char operands[TDBG_OPERANDS_MAX];
} tdbg_insn;

/* Disassembles up to max_instructions instructions starting at address, from
 * target memory (not the on-disk file).  Intel syntax.  max_instructions must
 * be 1..TDBG_MAX_DISASSEMBLE_INSTRUCTIONS.
 *
 * On entry *inout_count is the capacity of out (number of tdbg_insn).  On
 * success it is the number actually decoded (0 is possible if the bytes are
 * invalid; this is not an error).  Every out[i].struct_size must be
 * >= sizeof(tdbg_insn).  Strings are NUL-terminated; when a value does not
 * fit, TDBG_INSN_FLAG_TRUNCATED is set.  Valid only in TDBG_STATE_STOPPED. */
TDBG_API tdbg_status tdbg_disassemble(tdbg_session* session, tdbg_u64 address,
                                      tdbg_size_t max_instructions, tdbg_insn* out,
                                      tdbg_size_t* inout_count);

/* ------------------------------------------------------------------------- */
/* Detach                                                                    */
/* ------------------------------------------------------------------------- */

/* Restores all breakpoints and detaches from the target.  Valid only in
 * TDBG_STATE_STOPPED.  Any pending signal is suppressed on detach (documented
 * in docs/ptrace.md).  On success the session is TDBG_STATE_DETACHED.  The
 * CLI treats detach as terminal. */
TDBG_API tdbg_status tdbg_detach(tdbg_session* session);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* TINYDBG_TINYDBG_H_ */
