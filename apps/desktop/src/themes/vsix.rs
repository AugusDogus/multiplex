//! Reads the color themes in a VS Code extension, a zip archive. Nothing in it is run, written to
//! disk or fetched.
use std::collections::HashMap;

use serde::Deserialize;

use super::{
    Theme,
    vscode::{self, MAX_BYTES, Source, from_source, strip_jsonc},
};

pub const MAX_ARCHIVE: usize = 20 * 1024 * 1024;
const MAX_FILES: usize = 2000;
/// All theme files together, once expanded.
const MAX_EXPANDED: usize = 8 * MAX_BYTES;
const MAX_THEMES: usize = 40;
const MAX_INCLUDES: usize = 8;
const MANIFEST: &str = "extension/package.json";

const CORRUPT: &str = "The extension archive could not be read. Try another extension. Your saved themes are unchanged.";
const TOO_BIG: &str = "The extension is larger than Multiplex can import. Choose a smaller one. Your saved themes are unchanged.";

#[derive(Deserialize)]
struct Manifest {
    contributes: Contributes,
}

#[derive(Deserialize)]
struct Contributes {
    #[serde(default)]
    themes: Vec<Contribution>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Contribution {
    label: Option<String>,
    path: String,
    ui_theme: Option<String>,
}

type Files = HashMap<String, Vec<u8>>;

pub fn read(archive: &[u8]) -> Result<Vec<Theme>, String> {
    let files = unzip(archive)?;
    let manifest: Manifest = json(&files, MANIFEST)?;
    let themes = &manifest.contributes.themes;
    if themes.is_empty() || themes.len() > MAX_THEMES {
        return Err("This extension has no color themes. Choose another one.".into());
    }
    themes
        .iter()
        .map(|theme| {
            let path = resolve(&theme.path, MANIFEST)?;
            let source = Source {
                name: theme.label.clone(),
                kind: theme.ui_theme.clone(),
                ..load(&files, &path, 0)?
            };
            let filename = path.rsplit('/').next().unwrap_or(&path);
            from_source(&source, filename)
        })
        .collect()
}

fn json<T: serde::de::DeserializeOwned>(files: &Files, path: &str) -> Result<T, String> {
    let bytes = files
        .get(path)
        .ok_or_else(|| format!("The extension is missing {path}. Choose another extension."))?;
    serde_json::from_str(&strip_jsonc(&String::from_utf8_lossy(bytes))).map_err(|_| {
        format!(
            "{path} in this extension is not readable. No themes were added. Try another extension."
        )
    })
}

/// A theme with the colors of every file it includes under its own.
fn load(files: &Files, path: &str, depth: usize) -> Result<Source, String> {
    if depth >= MAX_INCLUDES {
        return Err(
            "This theme includes itself or too many other files. Choose another one.".into(),
        );
    }
    let mut source: vscode::Source = json(files, path)?;
    if let Some(include) = source.include.take() {
        let mut colors = load(files, &resolve(&include, path)?, depth + 1)?.colors;
        colors.extend(std::mem::take(&mut source.colors));
        source.colors = colors;
    }
    Ok(source)
}

/// Resolves a path named inside the archive, relative to the file that names it.
fn resolve(path: &str, from: &str) -> Result<String, String> {
    let bad = || "The theme points outside its extension. Choose another one.".to_owned();
    if path.starts_with('/') || path.contains(['\0', ':', '\\']) {
        return Err(bad());
    }
    let mut parts: Vec<&str> = from.split('/').collect();
    parts.pop();
    for part in path.split('/') {
        match part {
            "" | "." => {}
            ".." if parts.len() > 1 => {
                parts.pop();
            }
            ".." => return Err(bad()),
            part => parts.push(part),
        }
    }
    Ok(parts.join("/"))
}

/// The JSON files of a zip archive, found through its central directory.
fn unzip(zip: &[u8]) -> Result<Files, String> {
    const END: [u8; 4] = *b"PK\x05\x06";
    const ENTRY: [u8; 4] = *b"PK\x01\x02";
    const LOCAL: [u8; 4] = *b"PK\x03\x04";
    if zip.len() > MAX_ARCHIVE {
        return Err(TOO_BIG.into());
    }
    let word = |at: usize| {
        Some(usize::from(u16::from_le_bytes(
            zip.get(at..at + 2)?.try_into().ok()?,
        )))
    };
    let long =
        |at: usize| usize::try_from(u32::from_le_bytes(zip.get(at..at + 4)?.try_into().ok()?)).ok();
    let mut files = Files::new();
    let mut read = || -> Option<Result<(), String>> {
        // The end record sits before a comment of at most 64 KiB.
        let end = (0..=zip.len().checked_sub(22)?)
            .rev()
            .take(usize::from(u16::MAX) + 1)
            .find(|&at| zip[at..].starts_with(&END))?;
        let count = word(end + 10)?;
        if count > MAX_FILES {
            return Some(Err(TOO_BIG.into()));
        }
        let mut at = long(end + 16)?;
        let mut expanded = 0;
        for _ in 0..count {
            if !zip.get(at..)?.starts_with(&ENTRY) {
                return None;
            }
            let (method, packed, size) = (word(at + 10)?, long(at + 20)?, long(at + 24)?);
            let (name, extra, comment) = (word(at + 28)?, word(at + 30)?, word(at + 32)?);
            let local = long(at + 42)?;
            let path = std::str::from_utf8(zip.get(at + 46..at + 46 + name)?).ok()?;
            at += 46 + name + extra + comment;
            let lower = path.to_ascii_lowercase();
            if !path.starts_with("extension/")
                || !(lower.ends_with(".json") || lower.ends_with(".jsonc"))
            {
                continue;
            }
            // Other JSON, such as a language grammar, can be large. Only themes are read later.
            if size > MAX_BYTES {
                continue;
            }
            expanded += size;
            if expanded > MAX_EXPANDED {
                return Some(Err(TOO_BIG.into()));
            }
            if !zip.get(local..)?.starts_with(&LOCAL) {
                return None;
            }
            let start = local + 30 + word(local + 26)? + word(local + 28)?;
            let data = zip.get(start..start + packed)?;
            let bytes = match method {
                0 => data.to_vec(),
                8 => inflate(data, size)?,
                _ => return None,
            };
            files.insert(path.to_owned(), bytes);
        }
        Some(Ok(()))
    };
    read().unwrap_or_else(|| Err(CORRUPT.into()))?;
    Ok(files)
}

/// Bits of a DEFLATE stream, least significant first.
struct Bits<'a> {
    data: &'a [u8],
    at: usize,
}

impl Bits<'_> {
    fn bit(&mut self) -> Option<usize> {
        let byte = *self.data.get(self.at / 8)?;
        let bit = byte >> (self.at % 8) & 1;
        self.at += 1;
        Some(usize::from(bit))
    }

    fn take(&mut self, count: usize) -> Option<usize> {
        (0..count).try_fold(0, |value, i| Some(value | self.bit()? << i))
    }
}

/// Canonical Huffman codes: how many there are of each length, and their symbols in code order.
struct Codes {
    counts: [usize; 16],
    symbols: Vec<usize>,
}

impl Codes {
    fn new(lengths: &[usize]) -> Self {
        let mut counts = [0; 16];
        for &length in lengths {
            counts[length] += 1;
        }
        counts[0] = 0;
        let mut symbols: Vec<usize> = (0..lengths.len()).filter(|&s| lengths[s] > 0).collect();
        symbols.sort_by_key(|&s| lengths[s]);
        Self { counts, symbols }
    }

    fn read(&self, bits: &mut Bits<'_>) -> Option<usize> {
        let (mut code, mut first, mut index) = (0, 0, 0);
        for &count in &self.counts[1..] {
            code |= bits.bit()?;
            if code < first + count {
                return self.symbols.get(index + code - first).copied();
            }
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        None
    }
}

/// Expands DEFLATE data (RFC 1951) to exactly `size` bytes, or `None` when it is not that.
///
/// The archive reader needs only this much of a zip library, over at most 1 MB per file.
fn inflate(data: &[u8], size: usize) -> Option<Vec<u8>> {
    const LENGTHS: [(usize, usize); 29] = [
        (3, 0),
        (4, 0),
        (5, 0),
        (6, 0),
        (7, 0),
        (8, 0),
        (9, 0),
        (10, 0),
        (11, 1),
        (13, 1),
        (15, 1),
        (17, 1),
        (19, 2),
        (23, 2),
        (27, 2),
        (31, 2),
        (35, 3),
        (43, 3),
        (51, 3),
        (59, 3),
        (67, 4),
        (83, 4),
        (99, 4),
        (115, 4),
        (131, 5),
        (163, 5),
        (195, 5),
        (227, 5),
        (258, 0),
    ];
    const ORDER: [usize; 19] = [
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
    ];
    let mut bits = Bits { data, at: 0 };
    let mut out: Vec<u8> = Vec::with_capacity(size);
    loop {
        let last = bits.bit()? == 1;
        let (literals, distances) = match bits.take(2)? {
            0 => {
                let start = bits.at.div_ceil(8);
                let length = data.get(start..start + 2)?;
                let length = usize::from(u16::from_le_bytes(length.try_into().ok()?));
                out.extend(data.get(start + 4..start + 4 + length)?);
                bits.at = (start + 4 + length) * 8;
                if out.len() > size {
                    return None;
                }
                if last {
                    break;
                }
                continue;
            }
            1 => {
                let fixed: Vec<usize> = (0..288)
                    .map(|symbol| match symbol {
                        0..144 => 8,
                        144..256 => 9,
                        256..280 => 7,
                        _ => 8,
                    })
                    .collect();
                (Codes::new(&fixed), Codes::new(&[5; 30]))
            }
            2 => {
                let (literals, distances) = (bits.take(5)? + 257, bits.take(5)? + 1);
                let mut lengths = [0; 19];
                for &slot in &ORDER[..bits.take(4)? + 4] {
                    lengths[slot] = bits.take(3)?;
                }
                let codes = Codes::new(&lengths);
                let mut lengths: Vec<usize> = vec![];
                while lengths.len() < literals + distances {
                    let (value, repeat) = match codes.read(&mut bits)? {
                        16 => (*lengths.last()?, 3 + bits.take(2)?),
                        17 => (0, 3 + bits.take(3)?),
                        18 => (0, 11 + bits.take(7)?),
                        length => (length, 1),
                    };
                    lengths.extend(std::iter::repeat_n(value, repeat));
                }
                let (literal, distance) = lengths.split_at_checked(literals)?;
                (Codes::new(literal), Codes::new(distance.get(..distances)?))
            }
            _ => return None,
        };
        loop {
            match literals.read(&mut bits)? {
                256 => break,
                byte @ 0..256 => out.push(u8::try_from(byte).ok()?),
                symbol => {
                    let (base, extra) = *LENGTHS.get(symbol - 257)?;
                    let length = base + bits.take(extra)?;
                    let symbol = distances.read(&mut bits)?;
                    let extra = (symbol / 2).saturating_sub(1);
                    let base = if symbol < 4 {
                        symbol + 1
                    } else {
                        ((2 + symbol % 2) << extra) + 1
                    };
                    let start = out.len().checked_sub(base + bits.take(extra)?)?;
                    for i in start..start + length {
                        out.push(out[i]);
                    }
                }
            }
            if out.len() > size {
                return None;
            }
        }
        if last {
            break;
        }
    }
    (out.len() == size).then_some(out)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::process::{Command, Stdio};

    type TestResult<T = ()> = Result<T, Box<dyn std::error::Error>>;

    /// A zip of `files`, made by Python so the reader is not checked against itself.
    fn zip(files: &[(&str, &str)], method: &str) -> TestResult<Vec<u8>> {
        use std::io::Write;
        let script = format!(
            "import sys,json,zipfile,io
out=io.BytesIO()
with zipfile.ZipFile(out,'w',zipfile.{method}) as z:
    for name,text in json.load(sys.stdin): z.writestr(name,text)
sys.stdout.buffer.write(out.getvalue())"
        );
        let mut child = Command::new("python3")
            .args(["-I", "-c", &script])
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()?;
        let input = serde_json::to_vec(files)?;
        let mut stdin = child.stdin.take().ok_or("no stdin")?;
        stdin.write_all(&input)?;
        drop(stdin);
        Ok(child.wait_with_output()?.stdout)
    }

    const PACKAGE: &str = r#"{"contributes":{"themes":[
        {"label":"Night","uiTheme":"vs-dark","path":"./themes/night.json"},
        {"label":"Day","uiTheme":"vs","path":"themes/day.json"}]}}"#;

    #[test]
    fn an_extension_yields_its_themes_with_their_includes() -> TestResult {
        // Long enough to need dynamic Huffman codes and back references.
        let filler: Vec<_> = (0..4000).map(|i| format!("\"k{i}\": {i}")).collect();
        let night = format!(
            r##"{{"include":"../base.json","tokenColors":{{{}}},"colors":{{"editor.background":"#101010"}}}}"##,
            filler.join(",")
        );
        for method in ["ZIP_DEFLATED", "ZIP_STORED"] {
            let archive = zip(
                &[
                    ("extension/package.json", PACKAGE),
                    ("extension/themes/night.json", &night),
                    (
                        "extension/base.json",
                        r##"{"colors":{"editor.background":"#ffffff","button.background":"#4040ff"}}"##,
                    ),
                    (
                        "extension/themes/day.json",
                        r##"{"colors":{"editor.background":"#fafafa"}}"##,
                    ),
                    ("extension/readme.md", "ignored"),
                ],
                method,
            )?;
            let themes = read(&archive)?;
            assert_eq!(themes.len(), 2);
            assert_eq!(themes[0].name, "Night");
            assert_eq!(themes[0].appearance, super::super::Appearance::Dark);
            assert_eq!(themes[0].colors.background.0.r, 16);
            assert_eq!(themes[0].colors.primary.0.b, 255);
            assert_eq!(themes[1].appearance, super::super::Appearance::Light);
        }
        Ok(())
    }

    #[test]
    fn damaged_and_hostile_archives_are_refused() -> TestResult {
        assert_eq!(read(b"not a zip"), Err(CORRUPT.into()));
        let mut archive = zip(&[("extension/package.json", PACKAGE)], "ZIP_DEFLATED")?;
        // The themes it names are missing.
        let refused =
            |archive: &[u8], why: &str| matches!(read(archive), Err(error) if error.contains(why));
        assert!(refused(&archive, "missing"));
        let middle = archive.len() / 3;
        archive.truncate(middle);
        assert_eq!(read(&archive), Err(CORRUPT.into()));
        for path in ["../../etc/passwd", "/etc/passwd", "C:\\x", "a/../../../b"] {
            assert!(resolve(path, MANIFEST).is_err(), "{path}");
        }
        let looped = zip(
            &[
                (
                    "extension/package.json",
                    r#"{"contributes":{"themes":[{"path":"a.json"}]}}"#,
                ),
                ("extension/a.json", r#"{"include":"a.json"}"#),
            ],
            "ZIP_DEFLATED",
        )?;
        assert!(refused(&looped, "includes itself"));
        assert_eq!(inflate(&[0b111], 1), None);
        Ok(())
    }
}
