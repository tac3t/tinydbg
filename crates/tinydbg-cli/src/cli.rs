use std::ffi::{OsStr, OsString};
use std::os::unix::ffi::OsStrExt;

use clap::{Parser, Subcommand};

#[derive(Debug, Parser)]
#[command(
    name = "tinydbg",
    version,
    about = "Scriptable x86-64 Linux user-space debugger",
    disable_help_subcommand = true
)]
pub struct Cli {
    /// Run -ex commands without a prompt and exit when they finish.
    #[arg(long, global = true)]
    pub batch: bool,

    /// Execute a command (GDB-style -ex is also accepted; requires --batch).
    #[arg(short = 'x', long = "execute", value_name = "COMMAND", global = true)]
    pub execute: Vec<String>,

    /// Disable ANSI color output.
    #[arg(long, global = true)]
    pub no_color: bool,

    #[command(subcommand)]
    pub command: Command,
}

#[derive(Debug, Subcommand)]
pub enum Command {
    /// Start a program under the debugger.
    Run {
        /// Program and arguments; use `--` before a program whose name starts
        /// with a hyphen.
        #[arg(
            required = true,
            num_args = 1..,
            trailing_var_arg = true,
            allow_hyphen_values = true,
            value_name = "PROGRAM"
        )]
        program: Vec<OsString>,
    },

    /// Attach to an existing process (same user only).
    Attach {
        /// Process id to attach to.
        #[arg(value_parser = clap::value_parser!(i32).range(1..))]
        pid: i32,
    },
}

/// Translates the GDB-style multi-character `-ex` option into clap's
/// `--execute` before parsing.  Arguments after `--` are left untouched so a
/// target program may legitimately receive `-ex` as an argument.
pub fn translate_arguments(arguments: impl IntoIterator<Item = OsString>) -> Vec<OsString> {
    let mut translated = Vec::new();
    let mut passthrough = false;
    for argument in arguments {
        if passthrough {
            translated.push(argument);
            continue;
        }
        if argument == OsStr::new("--") {
            passthrough = true;
            translated.push(argument);
            continue;
        }
        let bytes = argument.as_bytes();
        if bytes == b"-ex" {
            translated.push(OsString::from("--execute"));
        } else if let Some(value) = bytes.strip_prefix(b"-ex=") {
            let mut replacement = Vec::with_capacity("--execute=".len() + value.len());
            replacement.extend_from_slice(b"--execute=");
            replacement.extend_from_slice(value);
            translated.push(OsStr::from_bytes(&replacement).to_owned());
        } else {
            translated.push(argument);
        }
    }
    translated
}

#[cfg(test)]
mod tests {
    use super::translate_arguments;
    use std::ffi::OsString;

    fn run(arguments: &[&str]) -> Vec<String> {
        translate_arguments(arguments.iter().map(|argument| OsString::from(*argument)))
            .into_iter()
            .map(|argument| argument.to_string_lossy().into_owned())
            .collect()
    }

    #[test]
    fn translates_ex_options() {
        assert_eq!(
            run(&["tinydbg", "--batch", "-ex", "c", "run", "--", "prog"]),
            vec!["tinydbg", "--batch", "--execute", "c", "run", "--", "prog"]
        );
        assert_eq!(
            run(&["tinydbg", "-ex=b main", "run"]),
            vec!["tinydbg", "--execute=b main", "run"]
        );
    }

    #[test]
    fn leaves_program_arguments_after_double_dash_alone() {
        assert_eq!(
            run(&["tinydbg", "run", "--", "prog", "-ex", "value"]),
            vec!["tinydbg", "run", "--", "prog", "-ex", "value"]
        );
        assert_eq!(
            run(&["tinydbg", "run", "--", "prog", "-example"]),
            vec!["tinydbg", "run", "--", "prog", "-example"]
        );
    }
}
