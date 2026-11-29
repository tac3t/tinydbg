// This module is the only place in the Rust crate that is allowed to contain
// unsafe code.  Everything below wraps one C ABI call and saves callers from
// raw pointers and buffer-length rules.
#![allow(unsafe_code)]

#[rustfmt::skip]
#[allow(
    unsafe_code,
    dead_code,
    non_camel_case_types,
    non_snake_case,
    non_upper_case_globals,
    clippy::all
)]
mod bindings;

pub(crate) use bindings::*;

use std::ffi::{CStr, CString};
use std::os::raw::c_char;
use std::ptr;
use std::slice;

use crate::error::TdbgError;

pub(crate) type SessionPtr = *mut tdbg_session;

fn status_name(status: tdbg_status) -> String {
    // SAFETY: tdbg_status_string returns a valid static NUL-terminated string
    // for every status value, including unknown ones.
    unsafe {
        let pointer = tdbg_status_string(status);
        if pointer.is_null() {
            return format!("tdbg_status({status})");
        }
        CStr::from_ptr(pointer).to_string_lossy().into_owned()
    }
}

fn last_error(session: SessionPtr) -> Option<String> {
    let mut length: tdbg_size_t = 0;
    // SAFETY: session is a live handle owned by Session; a NULL buffer is the
    // documented length-query form.
    let status = unsafe { tdbg_last_error(session, ptr::null_mut(), &mut length) };
    if status != TDBG_OK || length <= 1 || length > 1024 * 1024 {
        return None;
    }
    let mut buffer = vec![0u8; length as usize];
    let mut capacity = length;
    // SAFETY: buffer has `length` bytes and capacity is set to that length;
    // the core writes at most that many bytes including the NUL.
    let status =
        unsafe { tdbg_last_error(session, buffer.as_mut_ptr().cast::<c_char>(), &mut capacity) };
    if status != TDBG_OK || capacity != length {
        return None;
    }
    let end = capacity.saturating_sub(1) as usize;
    Some(String::from_utf8_lossy(&buffer[..end]).into_owned())
}

pub(crate) fn error_for(status: tdbg_status, session: Option<SessionPtr>) -> TdbgError {
    let message = session
        .and_then(last_error)
        .filter(|text| !text.is_empty())
        .unwrap_or_else(|| status_name(status));
    TdbgError { status, message }
}

fn check(status: tdbg_status, session: Option<SessionPtr>) -> Result<(), TdbgError> {
    if status == TDBG_OK {
        Ok(())
    } else {
        Err(error_for(status, session))
    }
}

pub(crate) fn create_session() -> Result<SessionPtr, TdbgError> {
    // SAFETY: tdbg_abi_version takes no arguments and returns a static value.
    let abi = unsafe { tdbg_abi_version() };
    if abi != TDBG_ABI_VERSION {
        return Err(TdbgError {
            status: TDBG_ERR_INTERNAL,
            message: format!(
                "libtinydbg ABI version {abi} does not match the CLI's expected version {TDBG_ABI_VERSION}; rebuild or reinstall the core"
            ),
        });
    }
    let mut raw: SessionPtr = ptr::null_mut();
    // SAFETY: raw points to a writable pointer; the core initializes it.
    let status = unsafe { tdbg_session_create(&mut raw) };
    check(status, None)?;
    if raw.is_null() {
        return Err(TdbgError {
            status: TDBG_ERR_INTERNAL,
            message: "tdbg_session_create returned a null session".to_owned(),
        });
    }
    Ok(raw)
}

pub(crate) fn destroy_session(session: SessionPtr) {
    if session.is_null() {
        return;
    }
    // SAFETY: session was created by create_session and is not used after this
    // call; destroy is explicitly idempotent-safe with respect to cleanup.
    unsafe {
        let _ = tdbg_session_destroy(session);
    }
}

pub(crate) fn session_state(session: SessionPtr) -> Result<tdbg_u32, TdbgError> {
    let mut state: tdbg_u32 = 0;
    // SAFETY: state points to writable memory; session is live.
    let status = unsafe { tdbg_session_state(session, &mut state) };
    check(status, Some(session))?;
    Ok(state)
}

pub(crate) fn session_pid(session: SessionPtr) -> Result<tdbg_i32, TdbgError> {
    let mut pid: tdbg_i32 = 0;
    // SAFETY: pid points to writable memory; session is live.
    let status = unsafe { tdbg_session_pid(session, &mut pid) };
    check(status, Some(session))?;
    Ok(pid)
}

pub(crate) fn attach(session: SessionPtr, pid: i32) -> Result<(), TdbgError> {
    // SAFETY: session is live and pid is a plain integer argument.
    let status = unsafe { tdbg_attach(session, pid) };
    check(status, Some(session))
}

pub(crate) fn spawn(
    session: SessionPtr,
    program: &CStr,
    arguments: &[CString],
) -> Result<(), TdbgError> {
    let mut pointers: Vec<*const c_char> =
        arguments.iter().map(|argument| argument.as_ptr()).collect();
    pointers.push(ptr::null());
    // SAFETY: every pointer is a valid NUL-terminated string that outlives the
    // call, the array is NULL-terminated, and session is live.
    let status = unsafe { tdbg_spawn(session, program.as_ptr(), pointers.as_ptr()) };
    check(status, Some(session))
}

pub(crate) fn continue_execution(session: SessionPtr) -> Result<(), TdbgError> {
    // SAFETY: session is live.
    let status = unsafe { tdbg_continue(session) };
    check(status, Some(session))
}

pub(crate) fn step(session: SessionPtr) -> Result<(), TdbgError> {
    // SAFETY: session is live.
    let status = unsafe { tdbg_step(session) };
    check(status, Some(session))
}

pub(crate) fn detach(session: SessionPtr) -> Result<(), TdbgError> {
    // SAFETY: session is live.
    let status = unsafe { tdbg_detach(session) };
    check(status, Some(session))
}

pub(crate) fn zeroed_event() -> tdbg_event {
    // SAFETY: tdbg_event is a C struct made of integers and arrays of
    // integers; the all-zero bit pattern is valid for it.
    let mut event: tdbg_event = unsafe { std::mem::zeroed() };
    event.struct_size = std::mem::size_of::<tdbg_event>() as tdbg_size_t;
    event
}

pub(crate) struct WaitRaw {
    pub status: tdbg_status,
    pub event: tdbg_event,
}

pub(crate) fn wait(session: SessionPtr) -> Result<WaitRaw, TdbgError> {
    let mut event = zeroed_event();
    // SAFETY: event has the correct struct_size and writable storage; session
    // is live and in the Running state.
    let status = unsafe { tdbg_wait(session, &mut event) };
    if status != TDBG_OK && status != TDBG_ERR_UNKNOWN_STOP {
        return Err(error_for(status, Some(session)));
    }
    Ok(WaitRaw { status, event })
}

pub(crate) fn breakpoint_add(
    session: SessionPtr,
    address: u64,
    kind: tdbg_u32,
) -> Result<u32, TdbgError> {
    let mut id: tdbg_u32 = 0;
    // SAFETY: id is writable; session is live and stopped.
    let status = unsafe { tdbg_breakpoint_add(session, address, kind, &mut id) };
    check(status, Some(session))?;
    Ok(id)
}

pub(crate) fn breakpoint_remove(session: SessionPtr, address: u64) -> Result<(), TdbgError> {
    // SAFETY: session is live and stopped.
    let status = unsafe { tdbg_breakpoint_remove(session, address) };
    check(status, Some(session))
}

pub(crate) fn breakpoint_remove_all(session: SessionPtr) -> Result<(), TdbgError> {
    // SAFETY: session is live and stopped.
    let status = unsafe { tdbg_breakpoint_remove_all(session) };
    check(status, Some(session))
}

#[derive(Debug, Clone, Copy, Default)]
pub(crate) struct RegsData {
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

pub(crate) fn get_regs(session: SessionPtr) -> Result<RegsData, TdbgError> {
    // SAFETY: tdbg_regs is a C struct of integers; all-zero is valid.
    let mut regs: tdbg_regs = unsafe { std::mem::zeroed() };
    regs.struct_size = std::mem::size_of::<tdbg_regs>() as tdbg_size_t;
    // SAFETY: regs has the correct struct_size and writable storage.
    let status = unsafe { tdbg_get_regs(session, &mut regs) };
    check(status, Some(session))?;
    Ok(RegsData {
        rax: regs.rax,
        rbx: regs.rbx,
        rcx: regs.rcx,
        rdx: regs.rdx,
        rsi: regs.rsi,
        rdi: regs.rdi,
        rbp: regs.rbp,
        rsp: regs.rsp,
        r8: regs.r8,
        r9: regs.r9,
        r10: regs.r10,
        r11: regs.r11,
        r12: regs.r12,
        r13: regs.r13,
        r14: regs.r14,
        r15: regs.r15,
        rip: regs.rip,
        rflags: regs.rflags,
        cs: regs.cs,
        ss: regs.ss,
        ds: regs.ds,
        es: regs.es,
        fs: regs.fs,
        gs: regs.gs,
        fs_base: regs.fs_base,
        gs_base: regs.gs_base,
    })
}

pub(crate) fn read_memory(
    session: SessionPtr,
    address: u64,
    buffer: &mut [u8],
) -> Result<usize, TdbgError> {
    let mut read: tdbg_size_t = 0;
    let pointer = if buffer.is_empty() {
        ptr::null_mut()
    } else {
        buffer.as_mut_ptr().cast::<std::ffi::c_void>()
    };
    // SAFETY: pointer is valid for buffer.len() bytes (or NULL for a
    // zero-length read), and read is writable.  The core bounds the size.
    let status = unsafe {
        tdbg_read_memory(
            session,
            address,
            pointer,
            buffer.len() as tdbg_size_t,
            &mut read,
        )
    };
    check(status, Some(session))?;
    Ok(read as usize)
}

pub(crate) fn write_memory(
    session: SessionPtr,
    address: u64,
    buffer: &[u8],
) -> Result<usize, TdbgError> {
    let mut written: tdbg_size_t = 0;
    let pointer = if buffer.is_empty() {
        ptr::null()
    } else {
        buffer.as_ptr().cast::<std::ffi::c_void>()
    };
    // SAFETY: pointer is valid for buffer.len() read-only bytes (or NULL for a
    // zero-length write); written is writable.
    let status = unsafe {
        tdbg_write_memory(
            session,
            address,
            pointer,
            buffer.len() as tdbg_size_t,
            &mut written,
        )
    };
    check(status, Some(session))?;
    Ok(written as usize)
}

pub(crate) fn maps_refresh(session: SessionPtr) -> Result<(), TdbgError> {
    // SAFETY: session is live and stopped.
    let status = unsafe { tdbg_maps_refresh(session) };
    check(status, Some(session))
}

pub(crate) fn maps_count(session: SessionPtr) -> Result<u64, TdbgError> {
    let mut count: tdbg_size_t = 0;
    // SAFETY: count is writable; session is live and stopped.
    let status = unsafe { tdbg_maps_count(session, &mut count) };
    check(status, Some(session))?;
    Ok(count)
}

#[derive(Debug, Clone)]
pub(crate) struct MapData {
    pub start: u64,
    pub end: u64,
    pub offset: u64,
    pub inode: u64,
    pub prot: u32,
    pub device_major: u32,
    pub device_minor: u32,
    pub path: Vec<u8>,
}

pub(crate) fn map(session: SessionPtr, index: u64) -> Result<MapData, TdbgError> {
    // SAFETY: tdbg_map_info is a C struct of integers; all-zero is valid.
    let mut raw: tdbg_map_info = unsafe { std::mem::zeroed() };
    raw.struct_size = std::mem::size_of::<tdbg_map_info>() as tdbg_size_t;

    let mut path = vec![0u8; 256];
    loop {
        let mut length = path.len() as tdbg_size_t;
        // SAFETY: raw has the correct struct_size; path is writable for
        // length bytes; length is in/out.
        let status = unsafe {
            tdbg_maps_get(
                session,
                index,
                &mut raw,
                path.as_mut_ptr().cast::<c_char>(),
                &mut length,
            )
        };
        if status == TDBG_ERR_BUFFER_TOO_SMALL {
            if length <= path.len() as tdbg_size_t || length > 1024 * 1024 {
                return Err(TdbgError {
                    status: TDBG_ERR_INTERNAL,
                    message: "tdbg_maps_get reported an invalid path length".to_owned(),
                });
            }
            path.resize(length as usize, 0);
            continue;
        }
        check(status, Some(session))?;
        let required = length as usize;
        if required == 0 || required > path.len() {
            return Err(TdbgError {
                status: TDBG_ERR_INTERNAL,
                message: "tdbg_maps_get returned an inconsistent path length".to_owned(),
            });
        }
        let bytes = path[..required - 1].to_vec();
        return Ok(MapData {
            start: raw.start,
            end: raw.end,
            offset: raw.offset,
            inode: raw.inode,
            prot: raw.prot,
            device_major: raw.device_major,
            device_minor: raw.device_minor,
            path: bytes,
        });
    }
}

pub(crate) fn resolve_symbol(session: SessionPtr, name: &CStr) -> Result<u64, TdbgError> {
    let mut address: tdbg_u64 = 0;
    // SAFETY: name is a valid NUL-terminated string; address is writable.
    let status = unsafe { tdbg_resolve_symbol(session, name.as_ptr(), &mut address) };
    check(status, Some(session))?;
    Ok(address)
}

#[derive(Debug, Clone)]
pub(crate) struct InsnData {
    pub address: u64,
    pub size: u32,
    pub flags: u32,
    pub bytes: Vec<u8>,
    pub mnemonic: String,
    pub operands: String,
}

fn c_array_to_string(array: &[c_char]) -> String {
    // SAFETY: c_char has the same layout as u8; the slice covers exactly the
    // array and is only read.
    let bytes = unsafe { slice::from_raw_parts(array.as_ptr().cast::<u8>(), array.len()) };
    let end = bytes
        .iter()
        .position(|&byte| byte == 0)
        .unwrap_or(bytes.len());
    String::from_utf8_lossy(&bytes[..end]).into_owned()
}

pub(crate) fn disassemble(
    session: SessionPtr,
    address: u64,
    max_instructions: usize,
) -> Result<Vec<InsnData>, TdbgError> {
    let mut raw: Vec<tdbg_insn> = (0..max_instructions)
        .map(|_| {
            // SAFETY: tdbg_insn is a C struct of integers and char arrays;
            // all-zero is valid.
            let mut instruction: tdbg_insn = unsafe { std::mem::zeroed() };
            instruction.struct_size = std::mem::size_of::<tdbg_insn>() as tdbg_size_t;
            instruction
        })
        .collect();
    let mut count = max_instructions as tdbg_size_t;
    // SAFETY: raw has max_instructions writable entries; count is in/out.
    let status = unsafe {
        tdbg_disassemble(
            session,
            address,
            max_instructions as tdbg_size_t,
            raw.as_mut_ptr(),
            &mut count,
        )
    };
    check(status, Some(session))?;
    let decoded = count as usize;
    if decoded > raw.len() {
        return Err(TdbgError {
            status: TDBG_ERR_INTERNAL,
            message: "tdbg_disassemble returned more instructions than requested".to_owned(),
        });
    }
    let mut instructions = Vec::with_capacity(decoded);
    for instruction in raw.iter().take(decoded) {
        let size = instruction.size.min(16) as usize;
        instructions.push(InsnData {
            address: instruction.address,
            size: instruction.size,
            flags: instruction.flags,
            bytes: instruction.bytes[..size].to_vec(),
            mnemonic: c_array_to_string(&instruction.mnemonic),
            operands: c_array_to_string(&instruction.operands),
        });
    }
    Ok(instructions)
}

/// Restores the default SIGPIPE disposition.  Rust ignores SIGPIPE at startup,
/// which turns a closed output pipe into a panic from the print macros.  A CLI
/// conventionally terminates on SIGPIPE instead.
pub(crate) fn restore_default_sigpipe() {
    type SignalHandler = Option<unsafe extern "C" fn(std::os::raw::c_int)>;
    unsafe extern "C" {
        fn signal(signum: std::os::raw::c_int, handler: SignalHandler) -> SignalHandler;
    }
    const SIGPIPE: std::os::raw::c_int = 13;
    // SAFETY: this is the libc signal(2) prototype; SIG_DFL is the null
    // function pointer, and changing SIGPIPE only affects this process.
    unsafe {
        let _ = signal(SIGPIPE, None);
    }
}
