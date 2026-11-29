use std::fmt;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Unit {
    Byte,
    Half,
    Word,
    Giant,
}

impl Unit {
    pub fn size(self) -> usize {
        match self {
            Unit::Byte => 1,
            Unit::Half => 2,
            Unit::Word => 4,
            Unit::Giant => 8,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ParsedCommand {
    Empty,
    Break(String),
    Continue,
    Step(u32),
    Registers,
    Examine {
        count: usize,
        unit: Unit,
        address: String,
    },
    Disassemble {
        address: Option<String>,
        count: usize,
    },
    Maps,
    Detach,
    Quit,
    Help,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ParseError {
    pub message: String,
}

impl ParseError {
    fn new(message: impl Into<String>) -> Self {
        ParseError {
            message: message.into(),
        }
    }
}

impl fmt::Display for ParseError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(&self.message)
    }
}

impl std::error::Error for ParseError {}

/// Parses a decimal or 0x-prefixed hexadecimal address literal.  Symbol names
/// are resolved separately through the core.
pub fn parse_literal_address(text: &str) -> Option<u64> {
    if let Some(hex) = text.strip_prefix("0x").or_else(|| text.strip_prefix("0X")) {
        if hex.is_empty() {
            return None;
        }
        return u64::from_str_radix(hex, 16).ok();
    }
    if !text.is_empty() && text.bytes().all(|byte| byte.is_ascii_digit()) {
        return text.parse::<u64>().ok();
    }
    None
}

fn one_argument<'a>(rest: &'a str, command: &str) -> Result<&'a str, ParseError> {
    if rest.is_empty() {
        return Err(ParseError::new(format!("{command} requires an argument")));
    }
    if rest.split_whitespace().count() != 1 {
        return Err(ParseError::new(format!(
            "{command} accepts exactly one argument"
        )));
    }
    Ok(rest)
}

fn no_arguments(rest: &str, command: &str) -> Result<(), ParseError> {
    if rest.is_empty() {
        Ok(())
    } else {
        Err(ParseError::new(format!(
            "{command} does not accept arguments"
        )))
    }
}

fn parse_count(text: &str, maximum: u32, command: &str) -> Result<u32, ParseError> {
    let count = text
        .parse::<u32>()
        .map_err(|_| ParseError::new(format!("invalid {command} count '{text}'")))?;
    if count == 0 || count > maximum {
        return Err(ParseError::new(format!(
            "{command} count must be 1..{maximum}"
        )));
    }
    Ok(count)
}

fn parse_examine(head: &str, rest: &str) -> Result<ParsedCommand, ParseError> {
    let spec = head
        .strip_prefix("x/")
        .ok_or_else(|| ParseError::new("expected x/<count><unit>"))?;
    let digit_end = spec
        .find(|character: char| !character.is_ascii_digit())
        .unwrap_or(spec.len());
    if digit_end == 0 {
        return Err(ParseError::new("x requires a count, for example x/16xb"));
    }
    let count = spec[..digit_end]
        .parse::<usize>()
        .map_err(|_| ParseError::new("invalid x count"))?;
    if count == 0 || count > 4096 {
        return Err(ParseError::new("x count must be 1..4096"));
    }

    let tail = &spec[digit_end..];
    let mut characters = tail.chars();
    let unit = match characters.next_back() {
        Some('b') => Unit::Byte,
        Some('h') => Unit::Half,
        Some('w') => Unit::Word,
        Some('g') => Unit::Giant,
        _ => {
            return Err(ParseError::new(
                "x unit must be b, h, w, or g (for example x/16xb)",
            ))
        }
    };
    let format = characters.as_str();
    if !format.is_empty() && format != "x" {
        return Err(ParseError::new(
            "only hexadecimal x output is supported in v0.1",
        ));
    }

    let address = one_argument(rest, "x")?.to_owned();
    Ok(ParsedCommand::Examine {
        count,
        unit,
        address,
    })
}

pub fn parse(line: &str) -> Result<ParsedCommand, ParseError> {
    let line = line.trim();
    if line.is_empty() {
        return Ok(ParsedCommand::Empty);
    }

    let (head, rest) = match line.find(char::is_whitespace) {
        Some(position) => (&line[..position], line[position..].trim()),
        None => (line, ""),
    };

    match head {
        "break" | "b" => {
            let argument = one_argument(rest, "break")?;
            Ok(ParsedCommand::Break(argument.to_owned()))
        }
        "continue" | "c" => {
            no_arguments(rest, "continue")?;
            Ok(ParsedCommand::Continue)
        }
        "stepi" | "si" => {
            if rest.is_empty() {
                return Ok(ParsedCommand::Step(1));
            }
            let tokens: Vec<&str> = rest.split_whitespace().collect();
            if tokens.len() != 1 {
                return Err(ParseError::new("stepi accepts at most one count"));
            }
            Ok(ParsedCommand::Step(parse_count(tokens[0], 10000, "stepi")?))
        }
        "regs" => {
            no_arguments(rest, "regs")?;
            Ok(ParsedCommand::Registers)
        }
        "info" => {
            let normalized = rest.split_whitespace().collect::<Vec<_>>().join(" ");
            match normalized.as_str() {
                "registers" => Ok(ParsedCommand::Registers),
                "proc mappings" => Ok(ParsedCommand::Maps),
                "" => Err(ParseError::new("info requires a subcommand")),
                _ => Err(ParseError::new(format!(
                    "unknown info subcommand '{normalized}'"
                ))),
            }
        }
        "disassemble" | "disas" => {
            let tokens: Vec<&str> = rest.split_whitespace().collect();
            match tokens.as_slice() {
                [] => Ok(ParsedCommand::Disassemble {
                    address: None,
                    count: 10,
                }),
                [address] => Ok(ParsedCommand::Disassemble {
                    address: Some((*address).to_owned()),
                    count: 10,
                }),
                [address, count] => Ok(ParsedCommand::Disassemble {
                    address: Some((*address).to_owned()),
                    count: parse_count(count, 256, "disassemble")? as usize,
                }),
                _ => Err(ParseError::new("disassemble accepts [address] [count]")),
            }
        }
        "maps" => {
            no_arguments(rest, "maps")?;
            Ok(ParsedCommand::Maps)
        }
        "detach" => {
            no_arguments(rest, "detach")?;
            Ok(ParsedCommand::Detach)
        }
        "quit" | "q" | "exit" => {
            no_arguments(rest, "quit")?;
            Ok(ParsedCommand::Quit)
        }
        "help" | "?" => {
            no_arguments(rest, "help")?;
            Ok(ParsedCommand::Help)
        }
        _ if head.starts_with("x/") => parse_examine(head, rest),
        _ => Err(ParseError::new(format!("unknown command '{head}'"))),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_breakpoints_and_aliases() {
        assert_eq!(
            parse("break main").unwrap(),
            ParsedCommand::Break("main".to_owned())
        );
        assert_eq!(
            parse("b 0x401000").unwrap(),
            ParsedCommand::Break("0x401000".to_owned())
        );
        assert!(parse("b").is_err());
        assert!(parse("b main extra").is_err());
    }

    #[test]
    fn parses_continue_step_and_quit() {
        assert_eq!(parse("c").unwrap(), ParsedCommand::Continue);
        assert_eq!(parse("continue").unwrap(), ParsedCommand::Continue);
        assert_eq!(parse("si").unwrap(), ParsedCommand::Step(1));
        assert_eq!(parse("stepi 3").unwrap(), ParsedCommand::Step(3));
        assert!(parse("stepi 0").is_err());
        assert!(parse("stepi 1 2").is_err());
        assert_eq!(parse("q").unwrap(), ParsedCommand::Quit);
        assert_eq!(parse("quit").unwrap(), ParsedCommand::Quit);
        assert!(parse("quit now").is_err());
    }

    #[test]
    fn parses_examine_forms() {
        assert_eq!(
            parse("x/16xb 0x401000").unwrap(),
            ParsedCommand::Examine {
                count: 16,
                unit: Unit::Byte,
                address: "0x401000".to_owned()
            }
        );
        assert_eq!(
            parse("x/8g main").unwrap(),
            ParsedCommand::Examine {
                count: 8,
                unit: Unit::Giant,
                address: "main".to_owned()
            }
        );
        assert_eq!(
            parse("x/4h 0x1000").unwrap(),
            ParsedCommand::Examine {
                count: 4,
                unit: Unit::Half,
                address: "0x1000".to_owned()
            }
        );
        assert!(parse("x/0xb 0x1000").is_err());
        assert!(parse("x/16d 0x1000").is_err());
        assert!(parse("x/16 0x1000").is_err());
        assert!(parse("x/16xb").is_err());
    }

    #[test]
    fn parses_info_and_disassemble_forms() {
        assert_eq!(parse("regs").unwrap(), ParsedCommand::Registers);
        assert_eq!(parse("info registers").unwrap(), ParsedCommand::Registers);
        assert_eq!(parse("info proc mappings").unwrap(), ParsedCommand::Maps);
        assert_eq!(parse("maps").unwrap(), ParsedCommand::Maps);
        assert_eq!(
            parse("disas").unwrap(),
            ParsedCommand::Disassemble {
                address: None,
                count: 10
            }
        );
        assert_eq!(
            parse("disassemble main 4").unwrap(),
            ParsedCommand::Disassemble {
                address: Some("main".to_owned()),
                count: 4
            }
        );
        assert!(parse("disas 1 2 3").is_err());
    }

    #[test]
    fn parses_literal_addresses() {
        assert_eq!(parse_literal_address("0x10"), Some(16));
        assert_eq!(parse_literal_address("0X10"), Some(16));
        assert_eq!(parse_literal_address("16"), Some(16));
        assert_eq!(parse_literal_address(""), None);
        assert_eq!(parse_literal_address("0x"), None);
        assert_eq!(parse_literal_address("main"), None);
        assert_eq!(parse_literal_address("-1"), None);
        assert_eq!(parse_literal_address("0xzz"), None);
    }

    #[test]
    fn empty_and_unknown_lines() {
        assert_eq!(parse("").unwrap(), ParsedCommand::Empty);
        assert_eq!(parse("   ").unwrap(), ParsedCommand::Empty);
        assert!(parse("frobnicate").is_err());
    }
}

#[cfg(test)]
mod robustness_tests {
    use super::*;

    fn xorshift(state: &mut u64) -> u64 {
        let mut value = *state;
        value ^= value << 13;
        value ^= value >> 7;
        value ^= value << 17;
        *state = value;
        value
    }

    #[test]
    fn parser_never_panics_on_arbitrary_text() {
        let mut state = 0x9E37_79B9_7F4A_7C15u64;
        for _ in 0..20_000 {
            let length = (xorshift(&mut state) % 40) as usize;
            let mut text = String::with_capacity(length);
            for _ in 0..length {
                let scalar = (xorshift(&mut state) % 0x300) as u32;
                if let Some(character) = char::from_u32(scalar) {
                    text.push(character);
                }
            }
            let _ = parse(&text);
            let _ = parse_literal_address(&text);
        }
    }
}
