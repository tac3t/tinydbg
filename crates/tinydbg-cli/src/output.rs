use std::io::IsTerminal;

/// Escapes bytes/strings that came from a debug target before they reach a
/// terminal.  Control characters, backslashes, DEL/C1 controls, and
/// bidirectional/zero-width formatting characters cannot inject escape
/// sequences or reorder the debugger's output.
pub fn escape_untrusted(text: &str) -> String {
    let mut escaped = String::with_capacity(text.len());
    for character in text.chars() {
        match character {
            '\\' => escaped.push_str("\\\\"),
            '\n' => escaped.push_str("\\n"),
            '\r' => escaped.push_str("\\r"),
            '\t' => escaped.push_str("\\t"),
            '\u{202a}'..='\u{202e}'
            | '\u{2066}'..='\u{2069}'
            | '\u{200b}'..='\u{200f}'
            | '\u{feff}' => {
                escaped.push_str(&format!("\\u{{{:x}}}", character as u32));
            }
            character if character.is_control() => {
                escaped.push_str(&format!("\\u{{{:x}}}", character as u32));
            }
            character => escaped.push(character),
        }
    }
    escaped
}

/// Escapes a byte string (for example a path from /proc/<pid>/maps).  Valid
/// UTF-8 is escaped character-wise; invalid bytes become \\xNN sequences.
pub fn escape_bytes(bytes: &[u8]) -> String {
    match std::str::from_utf8(bytes) {
        Ok(text) => escape_untrusted(text),
        Err(_) => {
            let mut escaped = String::with_capacity(bytes.len());
            for &byte in bytes {
                if (0x20..=0x7e).contains(&byte) && byte != b'\\' {
                    escaped.push(byte as char);
                } else if byte == b'\\' {
                    escaped.push_str("\\\\");
                } else {
                    escaped.push_str(&format!("\\x{byte:02x}"));
                }
            }
            escaped
        }
    }
}

pub fn format_address(address: u64) -> String {
    format!("0x{address:x}")
}

pub fn signal_name(signal: i32) -> String {
    let name = match signal {
        1 => "SIGHUP",
        2 => "SIGINT",
        3 => "SIGQUIT",
        4 => "SIGILL",
        5 => "SIGTRAP",
        6 => "SIGABRT",
        7 => "SIGBUS",
        8 => "SIGFPE",
        9 => "SIGKILL",
        10 => "SIGUSR1",
        11 => "SIGSEGV",
        12 => "SIGUSR2",
        13 => "SIGPIPE",
        14 => "SIGALRM",
        15 => "SIGTERM",
        16 => "SIGSTKFLT",
        17 => "SIGCHLD",
        18 => "SIGCONT",
        19 => "SIGSTOP",
        20 => "SIGTSTP",
        21 => "SIGTTIN",
        22 => "SIGTTOU",
        23 => "SIGURG",
        24 => "SIGXCPU",
        25 => "SIGXFSZ",
        26 => "SIGVTALRM",
        27 => "SIGPROF",
        28 => "SIGWINCH",
        29 => "SIGIO",
        30 => "SIGPWR",
        31 => "SIGSYS",
        34..=64 => "SIGRT",
        _ => return format!("SIG{signal}"),
    };
    if (34..=64).contains(&signal) {
        format!("SIGRT{signal}")
    } else {
        name.to_owned()
    }
}

pub fn permissions(prot: u32, shared: bool) -> String {
    let mut text = String::with_capacity(4);
    text.push(if prot & crate::ffi::TDBG_MAP_READ != 0 {
        'r'
    } else {
        '-'
    });
    text.push(if prot & crate::ffi::TDBG_MAP_WRITE != 0 {
        'w'
    } else {
        '-'
    });
    text.push(if prot & crate::ffi::TDBG_MAP_EXEC != 0 {
        'x'
    } else {
        '-'
    });
    text.push(if shared { 's' } else { 'p' });
    text
}

/// Terminal output policy.  Color is enabled only for an interactive REPL on
/// a TTY, never for batch mode, and `--no-color` always wins.
#[derive(Debug, Clone, Copy)]
pub struct Output {
    color: bool,
}

impl Output {
    pub fn new(no_color_flag: bool, batch: bool) -> Self {
        let no_color_env = std::env::var_os("NO_COLOR").is_some();
        let color = !no_color_flag && !batch && !no_color_env && std::io::stderr().is_terminal();
        Output { color }
    }

    pub fn error(&self, message: &str) {
        let escaped = escape_untrusted(message);
        if self.color {
            eprintln!("\x1b[1;31merror:\x1b[0m {escaped}");
        } else {
            eprintln!("error: {escaped}");
        }
    }

    pub fn warning(&self, message: &str) {
        let escaped = escape_untrusted(message);
        if self.color {
            eprintln!("\x1b[1;33mwarning:\x1b[0m {escaped}");
        } else {
            eprintln!("warning: {escaped}");
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn escapes_terminal_control_sequences() {
        assert_eq!(escape_untrusted("a\nb\tc\\d"), "a\\nb\\tc\\\\d");
        assert_eq!(escape_untrusted("\u{1b}[31mred"), "\\u{1b}[31mred");
        assert_eq!(
            escape_untrusted("safe UTF-8 \u{00e9}"),
            "safe UTF-8 \u{00e9}"
        );
        assert_eq!(escape_untrusted("bidi \u{202e}"), "bidi \\u{202e}");
    }

    #[test]
    fn escapes_invalid_utf8_paths() {
        assert_eq!(escape_bytes(b"/tmp/ok"), "/tmp/ok");
        assert_eq!(escape_bytes(b"/tmp/\xff"), "/tmp/\\xff");
        assert_eq!(escape_bytes(b"a\nb"), "a\\nb");
    }

    #[test]
    fn formats_addresses_and_signals() {
        assert_eq!(format_address(0x401126), "0x401126");
        assert_eq!(signal_name(11), "SIGSEGV");
        assert_eq!(signal_name(34), "SIGRT34");
        assert_eq!(signal_name(200), "SIG200");
    }

    #[test]
    fn formats_permissions() {
        assert_eq!(
            permissions(crate::ffi::TDBG_MAP_READ | crate::ffi::TDBG_MAP_EXEC, false),
            "r-xp"
        );
        assert_eq!(
            permissions(crate::ffi::TDBG_MAP_READ | crate::ffi::TDBG_MAP_WRITE, true),
            "rw-s"
        );
    }
}
