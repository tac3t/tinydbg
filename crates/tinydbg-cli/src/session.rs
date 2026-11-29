use std::ffi::{CString, OsStr, OsString};
use std::fmt;
use std::marker::PhantomData;
use std::os::unix::ffi::OsStrExt;

use crate::error::TdbgError;
use crate::ffi;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum State {
    Created,
    Stopped,
    Running,
    Exited,
    Detached,
    Error,
}

// The wrapper carries the full ABI payload so callers can grow without an ABI
// change; the v0.1 command layer intentionally consumes a subset.
#[allow(dead_code)]
#[derive(Debug, Clone)]
pub enum Event {
    Breakpoint {
        pid: i32,
        address: u64,
        signal: i32,
    },
    Step {
        pid: i32,
        signal: i32,
    },
    Watchpoint {
        pid: i32,
        address: u64,
        signal: i32,
    },
    Signal {
        pid: i32,
        signal: i32,
        si_code: i32,
        si_addr: u64,
        si_pid: i32,
        si_uid: u32,
    },
    Exec {
        pid: i32,
        ptrace_event: u32,
    },
    Ptrace {
        pid: i32,
        ptrace_event: u32,
    },
    Exited {
        pid: i32,
        exit_code: i32,
    },
    Signaled {
        pid: i32,
        signal: i32,
    },
}

#[allow(dead_code)] // pid is retained for callers/diagnostics; CLI uses the rest.
#[derive(Debug, Clone)]
pub struct UnknownStop {
    pub pid: i32,
    pub signal: i32,
    pub si_code: i32,
    pub si_addr: u64,
    pub raw_status: i32,
}

#[derive(Debug, Clone)]
pub enum WaitOutcome {
    Event(Event),
    UnknownStop(UnknownStop),
}

#[derive(Debug, Clone, Copy, Default)]
pub struct Registers {
    pub rax: u64,
    pub rbx: u64,
    pub rcx: u64,
    pub rdx: u64,
    pub rsi: u64,
    pub rdi: u64,
    pub rbp: u64,
    pub rsp: u64,
    pub r8: u64,
    pub r9: u64,
    pub r10: u64,
    pub r11: u64,
    pub r12: u64,
    pub r13: u64,
    pub r14: u64,
    pub r15: u64,
    pub rip: u64,
    pub rflags: u64,
    pub cs: u64,
    pub ss: u64,
    pub ds: u64,
    pub es: u64,
    pub fs: u64,
    pub gs: u64,
    pub fs_base: u64,
    pub gs_base: u64,
}

impl Registers {
    pub fn named_values(&self) -> [(&'static str, u64); 26] {
        [
            ("rax", self.rax),
            ("rbx", self.rbx),
            ("rcx", self.rcx),
            ("rdx", self.rdx),
            ("rsi", self.rsi),
            ("rdi", self.rdi),
            ("rbp", self.rbp),
            ("rsp", self.rsp),
            ("r8", self.r8),
            ("r9", self.r9),
            ("r10", self.r10),
            ("r11", self.r11),
            ("r12", self.r12),
            ("r13", self.r13),
            ("r14", self.r14),
            ("r15", self.r15),
            ("rip", self.rip),
            ("rflags", self.rflags),
            ("cs", self.cs),
            ("ss", self.ss),
            ("ds", self.ds),
            ("es", self.es),
            ("fs", self.fs),
            ("gs", self.gs),
            ("fs_base", self.fs_base),
            ("gs_base", self.gs_base),
        ]
    }
}

#[derive(Debug, Clone)]
pub struct MapEntry {
    pub start: u64,
    pub end: u64,
    pub offset: u64,
    pub inode: u64,
    pub prot: u32,
    pub device_major: u32,
    pub device_minor: u32,
    pub path: Vec<u8>,
}

#[derive(Debug, Clone)]
pub struct Instruction {
    pub address: u64,
    pub size: u32,
    pub flags: u32,
    pub bytes: Vec<u8>,
    pub mnemonic: String,
    pub operands: String,
}

impl Instruction {
    pub fn truncated(&self) -> bool {
        self.flags & ffi::TDBG_INSN_FLAG_TRUNCATED != 0
    }
}

fn internal(message: impl Into<String>) -> TdbgError {
    TdbgError {
        status: ffi::TDBG_ERR_INTERNAL,
        message: message.into(),
    }
}

fn invalid_argument(message: impl Into<String>) -> TdbgError {
    TdbgError {
        status: ffi::TDBG_ERR_INVALID_ARGUMENT,
        message: message.into(),
    }
}

fn state_from_raw(raw: u32) -> Result<State, TdbgError> {
    match raw {
        ffi::TDBG_STATE_CREATED => Ok(State::Created),
        ffi::TDBG_STATE_STOPPED => Ok(State::Stopped),
        ffi::TDBG_STATE_RUNNING => Ok(State::Running),
        ffi::TDBG_STATE_EXITED => Ok(State::Exited),
        ffi::TDBG_STATE_DETACHED => Ok(State::Detached),
        ffi::TDBG_STATE_ERROR => Ok(State::Error),
        other => Err(internal(format!("unknown session state {other}"))),
    }
}

fn event_from_raw(raw: &ffi::tdbg_event) -> Result<Event, TdbgError> {
    let pid = raw.pid;
    match raw.kind {
        ffi::TDBG_EVENT_BREAKPOINT => Ok(Event::Breakpoint {
            pid,
            address: raw.address,
            signal: raw.signal,
        }),
        ffi::TDBG_EVENT_STEP => Ok(Event::Step {
            pid,
            signal: raw.signal,
        }),
        ffi::TDBG_EVENT_WATCHPOINT => Ok(Event::Watchpoint {
            pid,
            address: raw.address,
            signal: raw.signal,
        }),
        ffi::TDBG_EVENT_SIGNAL => Ok(Event::Signal {
            pid,
            signal: raw.signal,
            si_code: raw.siginfo_code,
            si_addr: raw.siginfo_addr,
            si_pid: raw.siginfo_pid,
            si_uid: raw.siginfo_uid,
        }),
        ffi::TDBG_EVENT_EXEC => Ok(Event::Exec {
            pid,
            ptrace_event: raw.ptrace_event,
        }),
        ffi::TDBG_EVENT_PTRACE => Ok(Event::Ptrace {
            pid,
            ptrace_event: raw.ptrace_event,
        }),
        ffi::TDBG_EVENT_EXITED => Ok(Event::Exited {
            pid,
            exit_code: raw.exit_code,
        }),
        ffi::TDBG_EVENT_SIGNALED => Ok(Event::Signaled {
            pid,
            signal: raw.signal,
        }),
        other => Err(internal(format!("unknown event kind {other}"))),
    }
}

/// Safe owner of a tdbg_session.  The C core is single-threaded, so this type
/// is deliberately !Send and !Sync.  Drop performs last-resort cleanup.
pub struct Session {
    raw: ffi::SessionPtr,
    _not_send_or_sync: PhantomData<*mut ()>,
}

impl fmt::Debug for Session {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter
            .debug_struct("Session")
            .field("raw", &self.raw)
            .finish()
    }
}

impl Session {
    pub fn create() -> Result<Self, TdbgError> {
        Ok(Session {
            raw: ffi::create_session()?,
            _not_send_or_sync: PhantomData,
        })
    }

    /// Spawns `program` with `arguments` as argv[1..].  argv[0] is set to
    /// program, mirroring execvp conventions.
    pub fn spawn(&mut self, program: &OsStr, arguments: &[OsString]) -> Result<(), TdbgError> {
        let program_c = CString::new(program.as_bytes())
            .map_err(|_| invalid_argument("the program path contains an interior NUL byte"))?;
        let mut strings = Vec::with_capacity(arguments.len() + 1);
        strings.push(program_c.clone());
        for argument in arguments {
            let value = CString::new(argument.as_bytes())
                .map_err(|_| invalid_argument("an argument contains an interior NUL byte"))?;
            strings.push(value);
        }
        ffi::spawn(self.raw, &program_c, &strings)
    }

    pub fn attach(&mut self, pid: i32) -> Result<(), TdbgError> {
        ffi::attach(self.raw, pid)
    }

    pub fn continue_execution(&mut self) -> Result<(), TdbgError> {
        ffi::continue_execution(self.raw)
    }

    pub fn step(&mut self) -> Result<(), TdbgError> {
        ffi::step(self.raw)
    }

    pub fn wait(&mut self) -> Result<WaitOutcome, TdbgError> {
        let raw = ffi::wait(self.raw)?;
        if raw.status == ffi::TDBG_ERR_UNKNOWN_STOP {
            return Ok(WaitOutcome::UnknownStop(UnknownStop {
                pid: raw.event.pid,
                signal: raw.event.signal,
                si_code: raw.event.siginfo_code,
                si_addr: raw.event.siginfo_addr,
                raw_status: raw.event.raw_status,
            }));
        }
        Ok(WaitOutcome::Event(event_from_raw(&raw.event)?))
    }

    pub fn detach(&mut self) -> Result<(), TdbgError> {
        ffi::detach(self.raw)
    }

    pub fn state(&self) -> Result<State, TdbgError> {
        state_from_raw(ffi::session_state(self.raw)?)
    }

    pub fn pid(&self) -> Result<i32, TdbgError> {
        ffi::session_pid(self.raw)
    }

    pub fn add_breakpoint(&mut self, address: u64) -> Result<u32, TdbgError> {
        ffi::breakpoint_add(self.raw, address, ffi::TDBG_BREAKPOINT_SOFTWARE)
    }

    #[allow(dead_code)] // Part of the safe ABI wrapper; no v0.1 CLI command yet.
    pub fn remove_breakpoint(&mut self, address: u64) -> Result<(), TdbgError> {
        ffi::breakpoint_remove(self.raw, address)
    }

    #[allow(dead_code)] // Part of the safe ABI wrapper; no v0.1 CLI command yet.
    pub fn remove_all_breakpoints(&mut self) -> Result<(), TdbgError> {
        ffi::breakpoint_remove_all(self.raw)
    }

    pub fn registers(&mut self) -> Result<Registers, TdbgError> {
        let raw = ffi::get_regs(self.raw)?;
        Ok(Registers {
            rax: raw.rax,
            rbx: raw.rbx,
            rcx: raw.rcx,
            rdx: raw.rdx,
            rsi: raw.rsi,
            rdi: raw.rdi,
            rbp: raw.rbp,
            rsp: raw.rsp,
            r8: raw.r8,
            r9: raw.r9,
            r10: raw.r10,
            r11: raw.r11,
            r12: raw.r12,
            r13: raw.r13,
            r14: raw.r14,
            r15: raw.r15,
            rip: raw.rip,
            rflags: raw.rflags,
            cs: raw.cs,
            ss: raw.ss,
            ds: raw.ds,
            es: raw.es,
            fs: raw.fs,
            gs: raw.gs,
            fs_base: raw.fs_base,
            gs_base: raw.gs_base,
        })
    }

    pub fn read_memory(&mut self, address: u64, buffer: &mut [u8]) -> Result<usize, TdbgError> {
        ffi::read_memory(self.raw, address, buffer)
    }

    #[allow(dead_code)] // Part of the safe ABI wrapper; no v0.1 CLI command yet.
    pub fn write_memory(&mut self, address: u64, buffer: &[u8]) -> Result<usize, TdbgError> {
        ffi::write_memory(self.raw, address, buffer)
    }

    pub fn refresh_maps(&mut self) -> Result<(), TdbgError> {
        ffi::maps_refresh(self.raw)
    }

    pub fn maps(&mut self) -> Result<Vec<MapEntry>, TdbgError> {
        let count = ffi::maps_count(self.raw)?;
        let mut entries = Vec::with_capacity(count.min(65536) as usize);
        for index in 0..count {
            let raw = ffi::map(self.raw, index)?;
            entries.push(MapEntry {
                start: raw.start,
                end: raw.end,
                offset: raw.offset,
                inode: raw.inode,
                prot: raw.prot,
                device_major: raw.device_major,
                device_minor: raw.device_minor,
                path: raw.path,
            });
        }
        Ok(entries)
    }

    pub fn resolve_symbol(&mut self, name: &str) -> Result<u64, TdbgError> {
        let name_c = CString::new(name)
            .map_err(|_| invalid_argument("the symbol name contains an interior NUL byte"))?;
        ffi::resolve_symbol(self.raw, &name_c)
    }

    pub fn disassemble(
        &mut self,
        address: u64,
        max_instructions: usize,
    ) -> Result<Vec<Instruction>, TdbgError> {
        if max_instructions == 0 || max_instructions > 256 {
            return Err(invalid_argument("instruction count must be 1..256"));
        }
        let raw = ffi::disassemble(self.raw, address, max_instructions)?;
        Ok(raw
            .into_iter()
            .map(|instruction| Instruction {
                address: instruction.address,
                size: instruction.size,
                flags: instruction.flags,
                bytes: instruction.bytes,
                mnemonic: instruction.mnemonic,
                operands: instruction.operands,
            })
            .collect())
    }
}

impl Drop for Session {
    fn drop(&mut self) {
        // No panic path: destroy is a C function that catches all C++
        // exceptions internally.
        ffi::destroy_session(self.raw);
    }
}
