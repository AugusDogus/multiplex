use serde::Deserialize;

/// What a seat's name says. Plex's own apps and ours join as
/// `{"userID":"81","deviceIdentifier":...,"deviceName":...}`.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct SeatName {
    #[serde(rename = "userID", deserialize_with = "account")]
    pub account: u64,
    #[serde(rename = "deviceIdentifier", default)]
    pub device: String,
    /// The app it joined with, or for Plex's own apps the name of the device.
    #[serde(rename = "deviceName", default)]
    pub app: String,
}

fn account<'de, D: serde::Deserializer<'de>>(from: D) -> Result<u64, D::Error> {
    #[derive(Deserialize)]
    #[serde(untagged)]
    enum Account {
        Number(u64),
        Text(String),
    }
    match Account::deserialize(from)? {
        Account::Number(id) => Ok(id),
        Account::Text(id) => id.parse().map_err(serde::de::Error::custom),
    }
}

impl SeatName {
    /// `None` for a plain name, as older apps have.
    #[must_use]
    pub fn read(name: &str) -> Option<Self> {
        serde_json::from_str(Self::bare(name)).ok()
    }

    /// A name without the underscores SyncPlay appends to one that is taken.
    #[must_use]
    pub fn bare(name: &str) -> &str {
        name.trim_end_matches('_')
    }

    /// Whether the seat goes on to the next episode by itself, as every app of ours does. They join
    /// as "Multiplex Web", "Multiplex Desktop" and so on, and consoles as "Multiplex".
    #[must_use]
    pub fn goes_on(name: &str) -> bool {
        Self::read(name).is_some_and(|seat| {
            let rest = seat.app.strip_prefix("Multiplex");
            rest.is_some_and(|rest| rest.is_empty() || rest.starts_with(' '))
        })
    }
}
