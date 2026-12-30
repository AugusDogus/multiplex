//! Reads what Plex sends when a part of it is odd. A detail that makes no sense is dropped, or else
//! the smallest thing around it that can go: a cast member without a name, not the film.
//!
//! Every list from Plex is read by [`rows`], [`places`] or [`list`], and every field of what is in
//! it by a function of this module. These read an odd value to its end before they refuse it, so
//! what follows is still read, in the same single pass that good answers take.
use std::{fmt, marker::PhantomData, str::FromStr};

use serde::{
    Deserialize, Deserializer,
    de::{
        DeserializeOwned, Error, IgnoredAny, IntoDeserializer, MapAccess, SeqAccess, Visitor,
        value::{MapAccessDeserializer, StringDeserializer},
    },
};

/// Any JSON value, with its objects read as `T` where they can be.
enum Json<T> {
    Null,
    Flag(bool),
    Number(String),
    Text(String),
    Object(Option<T>),
    /// The entries in their places, with nothing for those that are no `T`.
    List(Vec<Option<T>>),
}

impl<'de, T: Deserialize<'de>> Deserialize<'de> for Json<T> {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        struct Reader<T>(PhantomData<T>);

        impl<'de, T: Deserialize<'de>> Visitor<'de> for Reader<T> {
            type Value = Json<T>;

            fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                f.write_str("any JSON value")
            }
            fn visit_unit<E>(self) -> Result<Json<T>, E> {
                Ok(Json::Null)
            }
            fn visit_none<E>(self) -> Result<Json<T>, E> {
                Ok(Json::Null)
            }
            fn visit_some<D: Deserializer<'de>>(self, d: D) -> Result<Json<T>, D::Error> {
                Json::deserialize(d)
            }
            fn visit_bool<E>(self, value: bool) -> Result<Json<T>, E> {
                Ok(Json::Flag(value))
            }
            fn visit_u64<E>(self, value: u64) -> Result<Json<T>, E> {
                Ok(Json::Number(value.to_string()))
            }
            fn visit_i64<E>(self, value: i64) -> Result<Json<T>, E> {
                Ok(Json::Number(value.to_string()))
            }
            fn visit_f64<E>(self, value: f64) -> Result<Json<T>, E> {
                Ok(Json::Number(value.to_string()))
            }
            fn visit_str<E>(self, value: &str) -> Result<Json<T>, E> {
                Ok(Json::Text(value.to_owned()))
            }
            fn visit_string<E>(self, value: String) -> Result<Json<T>, E> {
                Ok(Json::Text(value))
            }
            fn visit_map<A: MapAccess<'de>>(self, mut map: A) -> Result<Json<T>, A::Error> {
                let object = T::deserialize(MapAccessDeserializer::new(&mut map)).ok();
                while map.next_entry::<IgnoredAny, IgnoredAny>()?.is_some() {}
                Ok(Json::Object(object))
            }
            fn visit_seq<A: SeqAccess<'de>>(self, mut seq: A) -> Result<Json<T>, A::Error> {
                let mut entries = vec![];
                while let Some(entry) = seq.next_element()? {
                    entries.push(match entry {
                        Json::Object(object) => object,
                        _ => None,
                    });
                }
                Ok(Json::List(entries))
            }
        }

        d.deserialize_any(Reader(PhantomData))
    }
}

/// Text, which Plex may send as a number.
fn words<'de, D: Deserializer<'de>>(d: D) -> Result<Option<String>, D::Error> {
    Ok(match Json::<IgnoredAny>::deserialize(d)? {
        Json::Text(text) | Json::Number(text) => Some(text),
        _ => None,
    })
}

/// Text that may be missing. Empty text is as good as none.
///
/// # Errors
/// Only when the answer is not JSON.
pub fn text<'de, D: Deserializer<'de>>(d: D) -> Result<Option<String>, D::Error> {
    Ok(words(d)?.filter(|text| !text.is_empty()))
}

/// Text that is empty when there is none.
///
/// # Errors
/// Only when the answer is not JSON.
pub fn text_or_empty<'de, D: Deserializer<'de>>(d: D) -> Result<String, D::Error> {
    Ok(words(d)?.unwrap_or_default())
}

/// The text without which something cannot be named or opened.
///
/// # Errors
/// When it is no text.
pub fn name<'de, D: Deserializer<'de>>(d: D) -> Result<String, D::Error> {
    words(d)?.ok_or_else(|| D::Error::custom("expected text"))
}

/// A number, which Plex may send as text.
///
/// # Errors
/// Only when the answer is not JSON.
pub fn number<'de, D: Deserializer<'de>, T: FromStr>(d: D) -> Result<Option<T>, D::Error> {
    Ok(words(d)?
        .filter(|text| text.starts_with(|c: char| c.is_ascii_digit() || c == '-'))
        .and_then(|text| text.parse().ok()))
}

/// The number without which something is of no use.
///
/// # Errors
/// When it is no such number.
pub fn whole_number<'de, D: Deserializer<'de>, T: FromStr>(d: D) -> Result<T, D::Error> {
    number(d)?.ok_or_else(|| D::Error::custom("expected a number"))
}

/// Yes or no, which Plex sends as a boolean, a bit or a bit as text.
///
/// # Errors
/// Only when the answer is not JSON.
pub fn flag_if_any<'de, D: Deserializer<'de>>(d: D) -> Result<Option<bool>, D::Error> {
    Ok(match Json::<IgnoredAny>::deserialize(d)? {
        Json::Flag(flag) => Some(flag),
        Json::Text(bit) | Json::Number(bit) if bit == "1" => Some(true),
        Json::Text(bit) | Json::Number(bit) if bit == "0" => Some(false),
        _ => None,
    })
}

/// The same, where nothing means no.
///
/// # Errors
/// Only when the answer is not JSON.
pub fn flag<'de, D: Deserializer<'de>>(d: D) -> Result<bool, D::Error> {
    Ok(flag_if_any(d)?.unwrap_or_default())
}

/// One of a few words, such as a sort's direction.
///
/// # Errors
/// Only when the answer is not JSON.
pub fn word<'de, D: Deserializer<'de>, T: DeserializeOwned>(d: D) -> Result<Option<T>, D::Error> {
    Ok(words(d)?.and_then(|word| {
        let word: StringDeserializer<serde::de::value::Error> = word.into_deserializer();
        T::deserialize(word).ok()
    }))
}

/// The same, where the usual word is what nothing means.
///
/// # Errors
/// Only when the answer is not JSON.
pub fn word_or_default<'de, D: Deserializer<'de>, T: DeserializeOwned + Default>(
    d: D,
) -> Result<T, D::Error> {
    Ok(word(d)?.unwrap_or_default())
}

/// The word without which something is of no use.
///
/// # Errors
/// When it is none of the words.
pub fn known_word<'de, D: Deserializer<'de>, T: DeserializeOwned>(d: D) -> Result<T, D::Error> {
    word(d)?.ok_or_else(|| D::Error::custom("expected a known word"))
}

/// An object that may be missing.
///
/// # Errors
/// Only when the answer is not JSON.
pub fn object<'de, D: Deserializer<'de>, T: Deserialize<'de>>(d: D) -> Result<Option<T>, D::Error> {
    Ok(match Json::deserialize(d)? {
        Json::Object(object) => object,
        _ => None,
    })
}

/// The object that something is about.
///
/// # Errors
/// When it cannot be read.
pub fn subject<'de, D: Deserializer<'de>, T: Deserialize<'de>>(d: D) -> Result<T, D::Error> {
    object(d)?.ok_or_else(|| D::Error::custom("expected an object"))
}

/// What a list in an answer holds, each in its place, with nothing for what cannot be read. For a
/// list that is read page by page.
///
/// # Errors
/// When it is no list, which must never look like an empty one.
pub fn places<'de, D: Deserializer<'de>, T: Deserialize<'de>>(
    d: D,
) -> Result<Vec<Option<T>>, D::Error> {
    match Json::deserialize(d)? {
        Json::List(entries) => Ok(entries),
        _ => Err(D::Error::custom("expected a list")),
    }
}

/// The entries of the list an answer is about, without those that cannot be read.
///
/// # Errors
/// When it is no list, which must never look like an empty one.
pub fn rows<'de, D: Deserializer<'de>, T: Deserialize<'de>>(d: D) -> Result<Vec<T>, D::Error> {
    Ok(places(d)?.into_iter().flatten().collect())
}

/// The entries of a list that is only a detail, such as a cast.
///
/// # Errors
/// Only when the answer is not JSON.
pub fn list<'de, D: Deserializer<'de>, T: Deserialize<'de>>(d: D) -> Result<Vec<T>, D::Error> {
    Ok(match Json::deserialize(d)? {
        Json::List(entries) => entries.into_iter().flatten().collect(),
        _ => vec![],
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    type TestResult = Result<(), Box<dyn std::error::Error>>;

    #[derive(Debug, Default, Deserialize, PartialEq)]
    struct Tag {
        #[serde(deserialize_with = "name")]
        tag: String,
        #[serde(default, deserialize_with = "number")]
        n: Option<u8>,
    }

    #[derive(Debug, Default, Deserialize, PartialEq)]
    #[serde(default)]
    struct Film {
        #[serde(deserialize_with = "list")]
        tags: Vec<Tag>,
        #[serde(deserialize_with = "object")]
        best: Option<Tag>,
        #[serde(deserialize_with = "flag")]
        on: bool,
        #[serde(deserialize_with = "text")]
        words: Option<String>,
    }

    #[derive(Debug, Deserialize)]
    struct Answer {
        #[serde(deserialize_with = "places")]
        films: Vec<Option<Film>>,
        #[serde(deserialize_with = "rows")]
        after: Vec<Tag>,
    }

    /// Read from text as from a server, and from a value that was read before.
    fn both<T: DeserializeOwned>(value: serde_json::Value) -> serde_json::Result<[T; 2]> {
        Ok([
            serde_json::from_str(&value.to_string())?,
            serde_json::from_value(value)?,
        ])
    }

    fn tag(tag: &str, n: Option<u8>) -> Tag {
        Tag { tag: tag.into(), n }
    }

    #[test]
    fn the_smallest_thing_that_can_go_is_what_goes() -> TestResult {
        // Whatever stands where something else belongs, what follows it is still read.
        for odd in [
            json!(null),
            json!(true),
            json!(-7.5),
            json!("?"),
            json!([1, [{"tag": "deep"}]]),
            json!({"a": {"b": [1]}}),
        ] {
            let answer = json!({
                "films": [
                    {"tags": [{"tag": odd, "n": 1}, odd, {"n": 2}, {"tag": "y", "n": odd}],
                     "best": odd, "on": odd, "unknown": odd, "words": "last"},
                    odd,
                    {"tags": odd, "best": {"n": 4}, "on": 1}
                ],
                "after": [odd, {"tag": "end", "n": "3"}]
            });
            let is_text = odd.is_string() || odd.is_number();
            for Answer { films, after } in both(answer)? {
                assert_eq!(films.len(), 3, "{odd}");
                let film = films[0].as_ref().ok_or("the film went")?;
                assert_eq!(film.tags.len(), 1 + usize::from(is_text), "{odd}");
                assert_eq!(film.tags.last(), Some(&tag("y", None)), "{odd}");
                assert_eq!((&film.best, film.on), (&None, odd == true), "{odd}");
                assert_eq!(film.words.as_deref(), Some("last"), "{odd}");
                assert_eq!(films[1].is_some(), odd.is_object(), "{odd}");
                let bare = Film {
                    on: true,
                    ..Default::default()
                };
                assert_eq!(films[2], Some(bare), "{odd}");
                assert_eq!(after.last(), Some(&tag("end", Some(3))), "{odd}");
            }
        }
        Ok(())
    }

    #[test]
    fn what_is_no_list_is_an_error_and_broken_json_too() {
        for odd in [json!(null), json!("none"), json!({"tag": "x"}), json!(3)] {
            for (films, after) in [(odd.clone(), json!([])), (json!([]), odd)] {
                assert!(both::<Answer>(json!({"films": films, "after": after})).is_err());
            }
        }
        for broken in [
            r#"{"films":[{"tags":[{"tag":"x""#,
            r#"{"films":[{"on":tru}],"after":[]}"#,
            r#"{"films":[{"tags":[1,}]}],"after":[]}"#,
        ] {
            assert!(serde_json::from_str::<Answer>(broken).is_err(), "{broken}");
        }
    }
}
