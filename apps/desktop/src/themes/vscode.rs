//! Reads VS Code color themes and picks the colors Multiplex draws with.
use std::collections::HashMap;

use mpx_tokens::Rgba8;
use serde::Deserialize;

use super::{
    Appearance, Colors, Hex, Theme,
    color::{self, DARK_BELOW, flatten, luminance, readable},
};

pub const MAX_BYTES: usize = 1024 * 1024;

#[derive(Default, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct Source {
    pub name: Option<String>,
    pub display_name: Option<String>,
    #[serde(rename = "type")]
    pub kind: Option<String>,
    pub include: Option<String>,
    pub colors: HashMap<String, serde_json::Value>,
}

/// Drops comments and trailing commas, which VS Code allows in theme files.
pub fn strip_jsonc(source: &str) -> String {
    let mut out = String::with_capacity(source.len());
    let mut chars = source.trim_start_matches('\u{feff}').chars().peekable();
    let mut in_string = false;
    while let Some(c) = chars.next() {
        if in_string {
            out.push(c);
            match c {
                '\\' => out.extend(chars.next()),
                '"' => in_string = false,
                _ => {}
            }
            continue;
        }
        match (c, chars.peek()) {
            ('/', Some('/')) => {
                while chars.peek().is_some_and(|c| *c != '\n') {
                    chars.next();
                }
            }
            ('/', Some('*')) => {
                chars.next();
                let mut last = ' ';
                for c in chars.by_ref() {
                    if last == '*' && c == '/' {
                        break;
                    }
                    last = c;
                }
            }
            (']' | '}', _) => {
                let kept = out.trim_end().len();
                if out[..kept].ends_with(',') {
                    out.truncate(kept - 1);
                }
                out.push(c);
            }
            _ => {
                in_string = c == '"';
                out.push(c);
            }
        }
    }
    out
}

/// One theme file, chosen from disk.
pub fn parse(source: &str, filename: &str) -> Result<Theme, String> {
    if source.len() > MAX_BYTES {
        return Err(format!(
            "{filename} is larger than 1 MB. Export just the color theme and try again."
        ));
    }
    let theme: Source = serde_json::from_str(&strip_jsonc(source)).map_err(|_| {
        format!("{filename} is not a readable VS Code theme. Fix the file and try again. Your current theme is unchanged.")
    })?;
    if theme.include.is_some() {
        return Err(format!(
            "{filename} depends on another file. Search for its extension instead, or export a complete theme from VS Code with Generate Color Theme From Current Settings. Your current theme is unchanged."
        ));
    }
    from_source(&theme, filename)
}

pub fn from_source(source: &Source, filename: &str) -> Result<Theme, String> {
    let find = |key: &str| {
        source
            .colors
            .get(key)
            .and_then(|value| value.as_str())
            .and_then(color::parse)
    };
    let canvas = find("editor.background")
        .or_else(|| find("editorPane.background"))
        .ok_or_else(|| {
            format!("{filename} has no editor.background color. Export a complete color theme from VS Code and try again.")
        })?;
    let background = Rgba8 {
        a: u8::MAX,
        ..canvas
    };
    let appearance = match source.kind.as_deref() {
        Some("light" | "hc-light" | "vs") => Appearance::Light,
        Some("dark" | "hc-black" | "vs-dark") => Appearance::Dark,
        _ if luminance(background) < DARK_BELOW => Appearance::Dark,
        _ => Appearance::Light,
    };
    let standard = super::Skin::standard(appearance).page;
    let text = standard.text_primary;
    let pick = |base: Rgba8, fallback: Rgba8, keys: &[&str]| {
        keys.iter()
            .find_map(|key| find(key))
            .map_or(fallback, |found| flatten(found, base))
    };
    let tint = |base: Rgba8, amount: f32| color::blend(base, text, amount);

    let foreground = readable(
        background,
        pick(background, text, &["editor.foreground", "foreground"]),
    );
    let card = pick(
        background,
        tint(background, 0.035),
        &["editorWidget.background"],
    );
    let sidebar = pick(
        background,
        tint(background, 0.025),
        &["sideBar.background", "activityBar.background"],
    );
    let primary = pick(
        background,
        foreground,
        &["button.background", "focusBorder", "textLink.foreground"],
    );
    let accent = pick(
        background,
        tint(background, 0.1),
        &["list.hoverBackground", "list.activeSelectionBackground"],
    );
    let sidebar_accent = pick(
        sidebar,
        tint(sidebar, 0.1),
        &["list.inactiveSelectionBackground", "list.hoverBackground"],
    );
    let colors = Colors {
        background: Hex(background),
        foreground: Hex(foreground),
        card: Hex(card),
        primary: Hex(primary),
        primary_foreground: Hex(readable(
            primary,
            pick(primary, foreground, &["button.foreground"]),
        )),
        secondary: Hex(pick(
            background,
            tint(background, 0.08),
            &["button.secondaryBackground"],
        )),
        // Placeholders and the tab strip need to stand out from the canvas in any theme.
        muted: Hex(tint(background, 0.1)),
        muted_foreground: Hex(readable(
            background,
            pick(background, foreground, &["descriptionForeground"]),
        )),
        accent: Hex(accent),
        ring: Hex(pick(background, primary, &["focusBorder"])),
        sidebar: Hex(sidebar),
        sidebar_foreground: Hex(readable(
            sidebar,
            pick(sidebar, foreground, &["sideBar.foreground"]),
        )),
        sidebar_accent: Hex(sidebar_accent),
    };
    let stem = filename
        .rsplit(['/', '\\'])
        .next()
        .unwrap_or(filename)
        .trim_end_matches(".jsonc")
        .trim_end_matches(".json")
        .trim_end_matches("-color-theme");
    let name = [&source.display_name, &source.name]
        .into_iter()
        .flatten()
        .map(|name| name.trim())
        .chain([stem])
        .find(|name| !name.is_empty())
        .unwrap_or("VS Code theme");
    Ok(Theme {
        id: uuid::Uuid::new_v4().to_string(),
        name: name.chars().take(80).collect(),
        appearance,
        colors,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    type TestResult = Result<(), Box<dyn std::error::Error>>;

    #[test]
    fn a_vs_code_theme_maps_onto_multiplex_roles() -> TestResult {
        let theme = parse(
            r##"{
                // Night colors
                "name": "Night // not a comment",
                "type": "dark",
                "colors": {
                    "editor.background": "#101020",
                    "editor.foreground": "#e0e0f0",
                    "button.background": "#5050ff80", /* translucent */
                    "sideBar.background": "#080810",
                },
            }"##,
            "night-color-theme.json",
        )?;
        assert_eq!(theme.name, "Night // not a comment");
        assert_eq!(theme.appearance, Appearance::Dark);
        assert_eq!(theme.colors.background.0, Rgba8::new(16, 16, 32, 255));
        assert_eq!(theme.colors.sidebar.0, Rgba8::new(8, 8, 16, 255));
        // Half of the button color over the background.
        assert_eq!(theme.colors.primary.0, Rgba8::new(48, 48, 144, 255));
        assert!(color::contrast(theme.colors.primary.0, theme.colors.primary_foreground.0) >= 4.5);
        Ok(())
    }

    #[test]
    fn appearance_and_name_are_inferred_when_missing() -> TestResult {
        let theme = parse(
            r##"{"colors":{"editor.background":"#ffffff","foreground":"#eeeeee"}}"##,
            "/home/me/paper-color-theme.json",
        )?;
        assert_eq!(theme.appearance, Appearance::Light);
        assert_eq!(theme.name, "paper");
        // Pale text on white is replaced with something that reads.
        assert!(color::contrast(theme.colors.background.0, theme.colors.foreground.0) >= 4.5);
        Ok(())
    }

    #[test]
    fn unusable_files_say_what_to_do() {
        for (source, expected) in [
            ("not json", "readable"),
            (r#"{"colors":{}}"#, "editor.background"),
            (r#"{"include":"./base.json","colors":{}}"#, "another file"),
        ] {
            let result = parse(source, "x.json");
            assert!(
                matches!(&result, Err(error) if error.contains(expected)),
                "{source}: {result:?}"
            );
        }
    }

    #[test]
    fn commas_and_slashes_inside_strings_survive() -> TestResult {
        let json = strip_jsonc("{\"a\": \"x,}//\\\"/*\", \"b\": [1, 2, ], }");
        let value: serde_json::Value = serde_json::from_str(&json)?;
        assert_eq!(value["a"], "x,}//\"/*");
        assert_eq!(value["b"], serde_json::json!([1, 2]));
        Ok(())
    }
}
