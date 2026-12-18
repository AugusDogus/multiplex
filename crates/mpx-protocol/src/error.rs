use thiserror::Error;

/// Top-level protocol validation and serialization errors.
#[derive(Debug, Error, Clone, PartialEq, Eq)]
pub enum ProtocolError {
    #[error("missing required field: {field}")]
    MissingField { field: &'static str },
    #[error("invalid URI '{uri}': {reason}")]
    InvalidUri { uri: String, reason: &'static str },
    #[error("invalid protocol state: {reason}")]
    InvalidState { reason: String },
}
