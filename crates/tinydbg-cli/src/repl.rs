use rustyline::error::ReadlineError;
use rustyline::DefaultEditor;

use crate::commands::{execute, parse, Context};
use crate::error::Error;
use crate::session::Session;

pub fn run(session: &mut Session, context: &mut Context) -> Result<(), Error> {
    let mut editor = DefaultEditor::new().map_err(|error| {
        Error::internal(format!("failed to initialize the line editor: {error}"))
    })?;

    loop {
        if context.quit || context.detach {
            break;
        }
        match editor.readline("(tinydbg) ") {
            Ok(line) => {
                let line = line.trim();
                if line.is_empty() {
                    continue;
                }
                let _ = editor.add_history_entry(line);
                let command = match parse(line) {
                    Ok(command) => command,
                    Err(error) => {
                        context.output.error(&error.message);
                        continue;
                    }
                };
                if let Err(error) = execute(session, context, &command) {
                    context.output.error(&error.to_string());
                }
            }
            Err(ReadlineError::Interrupted) => {
                println!();
            }
            Err(ReadlineError::Eof) => break,
            Err(error) => return Err(Error::internal(format!("line editor failed: {error}"))),
        }
    }
    Ok(())
}
