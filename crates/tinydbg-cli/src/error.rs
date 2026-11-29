use std::fmt;

use crate::ffi;

/// Error returned by the safe session wrapper.  `status` is the raw
/// `tdbg_status` so callers can classify it without parsing the message.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TdbgError {
    pub status: u32,
    pub message: String,
}

impl TdbgError {
    pub fn exit_code(&self) -> u8 {
        if self.status == ffi::TDBG_ERR_PTRACE
            || self.status == ffi::TDBG_ERR_PERMISSION
            || self.status == ffi::TDBG_ERR_SPAWN
            || self.status == ffi::TDBG_ERR_SYSCALL
        {
            3
        } else if self.status == ffi::TDBG_ERR_INTERNAL || self.status == ffi::TDBG_ERR_WRONG_THREAD
        {
            4
        } else {
            1
        }
    }
}

impl fmt::Display for TdbgError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(&self.message)
    }
}

impl std::error::Error for TdbgError {}

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("{0}")]
    Usage(String),
    #[error("{0}")]
    Command(String),
    #[error("{0}")]
    Target(String),
    #[error("{0}")]
    Internal(String),
    #[error(transparent)]
    Tdbg(#[from] TdbgError),
}

impl Error {
    pub fn exit_code(&self) -> u8 {
        match self {
            Error::Usage(_) => 2,
            Error::Command(_) => 1,
            Error::Target(_) => 3,
            Error::Internal(_) => 4,
            Error::Tdbg(error) => error.exit_code(),
        }
    }

    pub fn command(message: impl Into<String>) -> Self {
        Error::Command(message.into())
    }

    pub fn target(message: impl Into<String>) -> Self {
        Error::Target(message.into())
    }

    pub fn internal(message: impl Into<String>) -> Self {
        Error::Internal(message.into())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tdbg(status: u32, message: &str) -> Error {
        Error::Tdbg(TdbgError {
            status,
            message: message.to_owned(),
        })
    }

    #[test]
    fn classifies_exit_codes() {
        assert_eq!(Error::Usage(String::new()).exit_code(), 2);
        assert_eq!(Error::Command(String::new()).exit_code(), 1);
        assert_eq!(Error::Target(String::new()).exit_code(), 3);
        assert_eq!(Error::Internal(String::new()).exit_code(), 4);
        assert_eq!(tdbg(ffi::TDBG_ERR_PTRACE, "ptrace").exit_code(), 3);
        assert_eq!(tdbg(ffi::TDBG_ERR_PERMISSION, "permission").exit_code(), 3);
        assert_eq!(tdbg(ffi::TDBG_ERR_SPAWN, "spawn").exit_code(), 3);
        assert_eq!(tdbg(ffi::TDBG_ERR_SYSCALL, "syscall").exit_code(), 3);
        assert_eq!(tdbg(ffi::TDBG_ERR_INTERNAL, "internal").exit_code(), 4);
        assert_eq!(tdbg(ffi::TDBG_ERR_WRONG_THREAD, "thread").exit_code(), 4);
        assert_eq!(tdbg(ffi::TDBG_ERR_NOT_FOUND, "missing").exit_code(), 1);
        assert_eq!(tdbg(ffi::TDBG_ERR_UNKNOWN_STOP, "unknown").exit_code(), 1);
    }
}
