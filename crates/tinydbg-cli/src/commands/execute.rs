use std::collections::HashMap;

use crate::commands::parse::{parse_literal_address, ParsedCommand, Unit};
use crate::error::Error;
use crate::ffi;
use crate::output::{
    escape_bytes, escape_untrusted, format_address, permissions, signal_name, Output,
};
use crate::session::{Event, Session, State, UnknownStop, WaitOutcome};

#[derive(Debug)]
pub struct Context {
    pub breakpoints: HashMap<u64, u32>,
    pub saw_signaled: bool,
    pub target_gone: bool,
    pub quit: bool,
    pub detach: bool,
    pub output: Output,
}

impl Context {
    pub fn new(output: Output) -> Self {
        Context {
            breakpoints: HashMap::new(),
            saw_signaled: false,
            target_gone: false,
            quit: false,
            detach: false,
            output,
        }
    }
}

const HELP_TEXT: &str = "\
Commands:
  break <address|symbol> (b)     set a software breakpoint
  continue (c)                   resume the target and wait for an event
  stepi [n] (si)                 execute n instructions (default 1)
  regs, info registers           show general-purpose registers
  x/<count><unit> <address>      examine memory; unit is b, h, w, or g
  disassemble [address] [count]  disassemble target memory (Intel syntax)
  maps, info proc mappings       list /proc/<pid>/maps
  detach                         restore breakpoints and detach
  quit (q, exit)                 quit
  help (?)                       show this help

Addresses may be 0x-prefixed hex, decimal, or an exact ELF symbol name.
Example: x/16xb g_buffer
";

fn require_target(session: &Session, context: &Context) -> Result<(), Error> {
    if context.target_gone {
        return Err(Error::command("no target is being debugged"));
    }
    match session.state().map_err(Error::from)? {
        State::Stopped => Ok(()),
        State::Created => Err(Error::command("no target is being debugged")),
        State::Running => Err(Error::command("target is running")),
        State::Exited => Err(Error::command("target has exited")),
        State::Detached => Err(Error::command("target is detached")),
        State::Error => Err(Error::command(
            "the target session is in an error state; quit and restart",
        )),
    }
}

fn resolve_address(session: &mut Session, spec: &str) -> Result<u64, Error> {
    if let Some(address) = parse_literal_address(spec) {
        return Ok(address);
    }
    session.resolve_symbol(spec).map_err(Error::from)
}

fn unknown_stop_error(stop: &UnknownStop) -> Error {
    Error::command(format!(
        "unrecognized stop in process {}: signal {} (si_code {}, si_addr {}, raw status 0x{:x}); detach or quit",
        stop.pid,
        signal_name(stop.signal),
        stop.si_code,
        format_address(stop.si_addr),
        stop.raw_status as u32
    ))
}

fn little_endian_value(bytes: &[u8]) -> u64 {
    let mut value = 0u64;
    for (index, byte) in bytes.iter().enumerate() {
        value |= u64::from(*byte) << (8 * index);
    }
    value
}

fn print_byte_dump(address: u64, bytes: &[u8]) {
    for (row, chunk) in bytes.chunks(16).enumerate() {
        let hex = chunk
            .iter()
            .map(|byte| format!("{byte:02x}"))
            .collect::<Vec<_>>()
            .join(" ");
        println!(
            "{}: {}",
            format_address(address.saturating_add((row * 16) as u64)),
            hex
        );
    }
}

fn print_unit_dump(address: u64, unit_size: usize, bytes: &[u8]) {
    let complete_units = bytes.len() / unit_size;
    let units_per_row = 16 / unit_size;
    let row_bytes = units_per_row * unit_size;
    for (row, chunk) in bytes[..complete_units * unit_size]
        .chunks(row_bytes)
        .enumerate()
    {
        let mut cells = Vec::with_capacity(units_per_row);
        for unit in chunk.chunks(unit_size) {
            cells.push(format!(
                "0x{:0width$x}",
                little_endian_value(unit),
                width = unit_size * 2
            ));
        }
        println!(
            "{}: {}",
            format_address(address.saturating_add((row * row_bytes) as u64)),
            cells.join(" ")
        );
    }
}

fn report_event(session: &mut Session, context: &mut Context, event: Event) -> Result<(), Error> {
    match event {
        Event::Breakpoint { address, .. } => {
            if let Some(id) = context.breakpoints.get(&address) {
                println!("Breakpoint {id}, {}", format_address(address));
            } else {
                println!("Breakpoint at {}", format_address(address));
            }
            Ok(())
        }
        Event::Step { .. } => match session.registers() {
            Ok(registers) => {
                println!("{}", format_address(registers.rip));
                Ok(())
            }
            Err(_) => {
                println!("single-step stop");
                Ok(())
            }
        },
        Event::Watchpoint {
            pid,
            address,
            signal,
        } => Err(Error::command(format!(
            "watchpoint event ({}) in process {pid} at {} is not supported in v0.1",
            signal_name(signal),
            format_address(address)
        ))),
        Event::Signal {
            pid,
            signal,
            si_code,
            si_addr,
            si_pid,
            si_uid,
        } => {
            let mut message = format!(
                "Process {pid} received signal {} (si_code {si_code}).",
                signal_name(signal)
            );
            if si_addr != 0 && matches!(signal, 4 | 5 | 7 | 8 | 11) {
                message.push_str(&format!(" Fault address {}.", format_address(si_addr)));
            }
            if signal == 17 {
                message.push_str(&format!(" Child pid {si_pid}, uid {si_uid}."));
            }
            println!("{message}");
            Ok(())
        }
        Event::Exec { pid, ptrace_event } => {
            context.breakpoints.clear();
            println!(
                "Process {pid} exec'd a new image (ptrace event {ptrace_event}); breakpoints cleared."
            );
            Ok(())
        }
        Event::Ptrace { pid, ptrace_event } => Err(Error::command(format!(
            "unhandled ptrace event {ptrace_event} in process {pid}"
        ))),
        Event::Exited { pid, exit_code } => {
            context.target_gone = true;
            println!("Process {pid} exited with code {exit_code}.");
            Ok(())
        }
        Event::Signaled { pid, signal } => {
            context.target_gone = true;
            context.saw_signaled = true;
            println!(
                "Process {pid} terminated by signal {}.",
                signal_name(signal)
            );
            Ok(())
        }
    }
}

fn report_wait(
    session: &mut Session,
    context: &mut Context,
    outcome: WaitOutcome,
) -> Result<(), Error> {
    match outcome {
        WaitOutcome::Event(event) => report_event(session, context, event),
        WaitOutcome::UnknownStop(stop) => Err(unknown_stop_error(&stop)),
    }
}

fn print_registers(session: &mut Session) -> Result<(), Error> {
    let registers = session.registers()?;
    for row in registers.named_values().chunks(4) {
        let cells = row
            .iter()
            .map(|(name, value)| format!("{name:>7}=0x{value:016x}"))
            .collect::<Vec<_>>()
            .join("  ");
        println!("{cells}");
    }
    Ok(())
}

fn examine(
    session: &mut Session,
    context: &mut Context,
    address: u64,
    count: usize,
    unit: Unit,
) -> Result<(), Error> {
    let requested = count
        .checked_mul(unit.size())
        .ok_or_else(|| Error::command("memory request is too large"))?;
    let mut buffer = vec![0u8; requested];
    let read = session.read_memory(address, &mut buffer)?;
    if read == 0 {
        return Err(Error::command(format!(
            "no memory readable at {}",
            format_address(address)
        )));
    }
    match unit {
        Unit::Byte => print_byte_dump(address, &buffer[..read]),
        other => print_unit_dump(address, other.size(), &buffer[..read]),
    }
    if read < requested {
        context.output.warning(&format!(
            "memory read stopped after {read} of {requested} bytes at {}",
            format_address(address)
        ));
        return Err(Error::command("memory read was partial"));
    }
    Ok(())
}

fn disassemble(
    session: &mut Session,
    address_spec: Option<&str>,
    count: usize,
) -> Result<(), Error> {
    let address = match address_spec {
        Some(spec) => resolve_address(session, spec)?,
        None => session.registers()?.rip,
    };
    let instructions = session.disassemble(address, count)?;
    if instructions.is_empty() {
        return Err(Error::command(format!(
            "no instructions decoded at {}",
            format_address(address)
        )));
    }
    for instruction in instructions {
        let byte_count = (instruction.size as usize).min(instruction.bytes.len());
        let bytes = instruction.bytes[..byte_count]
            .iter()
            .map(|byte| format!("{byte:02x}"))
            .collect::<Vec<_>>()
            .join(" ");
        let mnemonic = escape_untrusted(&instruction.mnemonic);
        let operands = escape_untrusted(&instruction.operands);
        let suffix = if operands.is_empty() {
            String::new()
        } else {
            format!(" {operands}")
        };
        let truncated = if instruction.truncated() {
            " [truncated]"
        } else {
            ""
        };
        println!(
            "{}: {bytes} {mnemonic}{suffix}{truncated}",
            format_address(instruction.address)
        );
    }
    Ok(())
}

fn print_maps(session: &mut Session) -> Result<(), Error> {
    session.refresh_maps()?;
    for entry in session.maps()? {
        let permission_text = permissions(entry.prot, entry.prot & ffi::TDBG_MAP_SHARED != 0);
        let range = format!(
            "{}-{}",
            format_address(entry.start),
            format_address(entry.end)
        );
        let device = format!("{:02x}:{:02x}", entry.device_major, entry.device_minor);
        let path = escape_bytes(&entry.path);
        if path.is_empty() {
            println!(
                "{range} {permission_text} 0x{:x} {device} {}",
                entry.offset, entry.inode
            );
        } else {
            println!(
                "{range} {permission_text} 0x{:x} {device} {} {path}",
                entry.offset, entry.inode
            );
        }
    }
    Ok(())
}

pub fn execute(
    session: &mut Session,
    context: &mut Context,
    command: &ParsedCommand,
) -> Result<(), Error> {
    match command {
        ParsedCommand::Empty => Ok(()),
        ParsedCommand::Help => {
            print!("{HELP_TEXT}");
            Ok(())
        }
        ParsedCommand::Quit => {
            context.quit = true;
            Ok(())
        }
        ParsedCommand::Break(spec) => {
            require_target(session, context)?;
            let address = resolve_address(session, spec)?;
            let id = session.add_breakpoint(address)?;
            context.breakpoints.insert(address, id);
            println!("Breakpoint {id} at {}", format_address(address));
            Ok(())
        }
        ParsedCommand::Continue => {
            require_target(session, context)?;
            session.continue_execution()?;
            let outcome = session.wait()?;
            report_wait(session, context, outcome)
        }
        ParsedCommand::Step(count) => {
            require_target(session, context)?;
            for _ in 0..*count {
                if context.target_gone {
                    break;
                }
                session.step()?;
                let outcome = session.wait()?;
                let was_step = matches!(&outcome, WaitOutcome::Event(Event::Step { .. }));
                report_wait(session, context, outcome)?;
                if !was_step || context.target_gone {
                    break;
                }
            }
            Ok(())
        }
        ParsedCommand::Registers => {
            require_target(session, context)?;
            print_registers(session)
        }
        ParsedCommand::Examine {
            count,
            unit,
            address,
        } => {
            require_target(session, context)?;
            let address = resolve_address(session, address)?;
            examine(session, context, address, *count, *unit)
        }
        ParsedCommand::Disassemble { address, count } => {
            require_target(session, context)?;
            disassemble(session, address.as_deref(), *count)
        }
        ParsedCommand::Maps => {
            require_target(session, context)?;
            print_maps(session)
        }
        ParsedCommand::Detach => {
            require_target(session, context)?;
            let pid = session.pid()?;
            session.detach()?;
            context.target_gone = true;
            context.detach = true;
            println!("Detached from process {pid}.");
            Ok(())
        }
    }
}
