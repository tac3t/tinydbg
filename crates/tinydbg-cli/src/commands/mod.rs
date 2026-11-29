pub mod execute;
pub mod parse;

pub use execute::{execute, Context};
pub use parse::parse;

use crate::error::Error;
use crate::session::Session;

pub fn run_batch(
    session: &mut Session,
    context: &mut Context,
    commands: &[String],
) -> Result<(), Error> {
    for line in commands {
        if context.quit || context.detach {
            break;
        }
        let parsed = parse(line).map_err(|error| Error::Command(error.message))?;
        execute(session, context, &parsed)?;
        if context.quit || context.detach {
            break;
        }
    }
    Ok(())
}
