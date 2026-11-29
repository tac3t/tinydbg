// `forbid(unsafe_code)` cannot be relaxed by the narrowly scoped
// `#[allow(unsafe_code)]` that this project requires for its single FFI
// module (rustc rejects allow under forbid).  `deny` gives the same default
// everywhere else, with ffi.rs as the only exception.
#![deny(unsafe_code)]

mod cli;
mod commands;
mod error;
mod ffi;
mod output;
mod repl;
mod session;

use std::io::IsTerminal;
use std::process::ExitCode;

use clap::Parser;

use crate::cli::{Cli, Command};
use crate::commands::{run_batch, Context};
use crate::error::Error;
use crate::output::{escape_untrusted, Output};
use crate::session::Session;

fn main() -> ExitCode {
    ffi::restore_default_sigpipe();
    let cli = Cli::parse_from(cli::translate_arguments(std::env::args_os()));
    let output = Output::new(cli.no_color, cli.batch);
    match run(cli, output) {
        Ok(code) => ExitCode::from(code),
        Err(error) => {
            eprintln!("tinydbg: {}", escape_untrusted(&error.to_string()));
            ExitCode::from(error.exit_code())
        }
    }
}

fn run(cli: Cli, output: Output) -> Result<u8, Error> {
    if cli.batch && cli.execute.is_empty() {
        return Err(Error::Usage(
            "--batch requires at least one -ex command".to_owned(),
        ));
    }
    if !cli.batch && !cli.execute.is_empty() {
        return Err(Error::Usage(
            "-ex requires --batch (interactive -ex is not supported in v0.1)".to_owned(),
        ));
    }
    if !cli.batch && !std::io::stdin().is_terminal() {
        return Err(Error::Usage(
            "interactive mode requires a TTY; use --batch -ex '<command>' for scripts".to_owned(),
        ));
    }

    let mut session = Session::create().map_err(|error| Error::Internal(error.message))?;

    match &cli.command {
        Command::Run { program } => {
            let (program_name, arguments) = program
                .split_first()
                .ok_or_else(|| Error::Usage("run requires a program".to_owned()))?;
            session
                .spawn(program_name, arguments)
                .map_err(|error| Error::target(error.message))?;
        }
        Command::Attach { pid } => {
            session
                .attach(*pid)
                .map_err(|error| Error::target(error.message))?;
        }
    }

    let mut context = Context::new(output);

    if cli.batch {
        run_batch(&mut session, &mut context, &cli.execute)?;
    } else {
        repl::run(&mut session, &mut context)?;
    }

    if context.saw_signaled {
        Ok(5)
    } else {
        Ok(0)
    }
}
