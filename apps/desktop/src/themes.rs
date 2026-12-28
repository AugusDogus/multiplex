//! Color themes: the palettes shipped with the app, those imported from VS Code, and how each one
//! maps onto Multiplex token names.
use std::sync::LazyLock;

use mpx_tokens::{Palette, Rgba8, Tier};
use serde::{Deserialize, Deserializer, Serialize, Serializer};

pub mod color;
pub mod open_vsx;
pub mod vscode;
pub mod vsix;

/// Themes a viewer can save.
const MAX_SAVED: usize = 100;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Appearance {
    Light,
    Dark,
}

impl Appearance {
    pub const ALL: [Self; 2] = [Self::Light, Self::Dark];

    pub const fn name(self) -> &'static str {
        match self {
            Self::Light => "light",
            Self::Dark => "dark",
        }
    }
}

/// Which appearance the app uses.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Scheme {
    #[default]
    System,
    Light,
    Dark,
}

impl Scheme {
    pub const ALL: [Self; 3] = [Self::System, Self::Light, Self::Dark];

    pub const fn label(self) -> &'static str {
        match self {
            Self::System => "System",
            Self::Light => "Light",
            Self::Dark => "Dark",
        }
    }

    pub const fn appearance(self, system_dark: bool) -> Appearance {
        match (self, system_dark) {
            (Self::Light, _) | (Self::System, false) => Appearance::Light,
            (Self::Dark, _) | (Self::System, true) => Appearance::Dark,
        }
    }
}

/// An opaque color written `#rrggbb`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Hex(pub Rgba8);

impl Serialize for Hex {
    fn serialize<S: Serializer>(&self, s: S) -> Result<S::Ok, S::Error> {
        s.serialize_str(&color::to_hex(self.0))
    }
}

impl<'de> Deserialize<'de> for Hex {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        let text = String::deserialize(d)?;
        color::parse(&text)
            .filter(|c| c.a == u8::MAX)
            .map(Self)
            .ok_or_else(|| serde::de::Error::custom("expected a #rrggbb color"))
    }
}

/// The roles Multiplex draws with, named as in the shared theme files.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub struct Colors {
    pub background: Hex,
    pub foreground: Hex,
    pub card: Hex,
    pub primary: Hex,
    pub primary_foreground: Hex,
    pub secondary: Hex,
    pub muted: Hex,
    pub muted_foreground: Hex,
    pub accent: Hex,
    pub ring: Hex,
    pub sidebar: Hex,
    pub sidebar_foreground: Hex,
    pub sidebar_accent: Hex,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Theme {
    pub id: String,
    pub name: String,
    pub appearance: Appearance,
    pub colors: Colors,
}

/// The two palettes a theme draws with. The sidebar has its own surface and text colors.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Skin {
    pub page: Palette,
    pub sidebar: Palette,
}

impl Skin {
    /// Multiplex's own colors, straight from the compiled tokens.
    pub const fn standard(appearance: Appearance) -> Self {
        let palette = mpx_tokens::palette(Tier::Tier1, matches!(appearance, Appearance::Light));
        Self {
            page: palette,
            sidebar: palette,
        }
    }
}

impl Theme {
    /// Status colors carry meaning, so they stay Multiplex's in every theme.
    pub fn skin(&self) -> Skin {
        let c = &self.colors;
        let page = Palette {
            canvas: c.background.0,
            surface1: c.card.0,
            surface2: c.accent.0,
            surface3: c.muted.0,
            surface4: c.secondary.0,
            text_primary: c.foreground.0,
            text_secondary: c.muted_foreground.0,
            text_tertiary: color::blend(c.background.0, c.muted_foreground.0, 0.8),
            accent: c.primary.0,
            on_accent: c.primary_foreground.0,
            accent_glow: Rgba8 {
                a: Skin::standard(self.appearance).page.accent_glow.a,
                ..c.ring.0
            },
            ..Skin::standard(self.appearance).page
        };
        let sidebar = Palette {
            canvas: c.sidebar.0,
            surface1: c.sidebar.0,
            surface2: color::blend(c.sidebar.0, c.sidebar_accent.0, 0.7),
            surface3: c.sidebar_accent.0,
            text_primary: c.sidebar_foreground.0,
            text_secondary: color::blend(c.sidebar.0, c.sidebar_foreground.0, 0.85),
            text_tertiary: color::blend(c.sidebar.0, c.sidebar_foreground.0, 0.65),
            ..page
        };
        Skin { page, sidebar }
    }
}

/// A named light and dark pair shipped with the app.
pub struct ThemePair {
    pub name: String,
    pub light: Theme,
    pub dark: Theme,
}

impl ThemePair {
    pub fn theme(&self, appearance: Appearance) -> &Theme {
        match appearance {
            Appearance::Light => &self.light,
            Appearance::Dark => &self.dark,
        }
    }
}

/// Preferences save a choice by its id, so ids stay as they are when a palette gets another name:
/// Berry is still `t3-chat`.
static BUILT_IN: LazyLock<Vec<ThemePair>> = LazyLock::new(|| {
    #[derive(Deserialize)]
    struct Entry {
        id: String,
        name: String,
        light: Colors,
        dark: Colors,
    }
    let entries: Vec<Entry> =
        serde_json::from_str(include_str!("../assets/built-in-themes.json")).unwrap_or_default();
    entries
        .into_iter()
        .map(
            |Entry {
                 id,
                 name,
                 light,
                 dark,
             }| {
                let theme = |appearance: Appearance, colors| Theme {
                    id: format!("builtin:{id}:{}", appearance.name()),
                    name: name.clone(),
                    appearance,
                    colors,
                };
                ThemePair {
                    light: theme(Appearance::Light, light),
                    dark: theme(Appearance::Dark, dark),
                    name: name.clone(),
                }
            },
        )
        .collect()
});

pub fn built_in() -> &'static [ThemePair] {
    &BUILT_IN
}

/// The viewer's light and dark choices. `None` is Multiplex's own colors.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Themes {
    pub saved: Vec<Theme>,
    light: Option<String>,
    dark: Option<String>,
}

impl Themes {
    pub fn chosen(&self, appearance: Appearance) -> Option<&str> {
        match appearance {
            Appearance::Light => self.light.as_deref(),
            Appearance::Dark => self.dark.as_deref(),
        }
    }

    pub fn choose(&mut self, appearance: Appearance, id: Option<String>) {
        match appearance {
            Appearance::Light => self.light = id,
            Appearance::Dark => self.dark = id,
        }
    }

    /// The chosen theme, or `None` for Multiplex's own colors. A choice whose theme is gone, or
    /// made for the other appearance, falls back to those.
    pub fn resolve(&self, appearance: Appearance) -> Option<&Theme> {
        let id = self.chosen(appearance)?;
        built_in()
            .iter()
            .map(|pair| pair.theme(appearance))
            .chain(&self.saved)
            .find(|theme| theme.id == id && theme.appearance == appearance)
    }

    pub fn skin(&self, appearance: Appearance) -> Skin {
        self.resolve(appearance)
            .map_or(Skin::standard(appearance), Theme::skin)
    }

    /// Saves imported themes and switches to the first of each appearance.
    pub fn install(&mut self, themes: Vec<Theme>) -> Result<usize, &'static str> {
        if self.saved.len() + themes.len() > MAX_SAVED {
            return Err(
                "These themes could not be saved. Multiplex keeps up to 100. Remove one you don't use and try again. Your saved themes are unchanged.",
            );
        }
        for appearance in Appearance::ALL {
            if let Some(first) = themes.iter().find(|t| t.appearance == appearance) {
                self.choose(appearance, Some(first.id.clone()));
            }
        }
        let added = themes.len();
        self.saved.extend(themes);
        Ok(added)
    }

    pub fn remove(&mut self, id: &str) {
        self.saved.retain(|theme| theme.id != id);
        for appearance in Appearance::ALL {
            if self.chosen(appearance) == Some(id) {
                self.choose(appearance, None);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn five_themes_ship_with_a_light_and_dark_side() {
        let names: Vec<_> = built_in().iter().map(|pair| pair.name.as_str()).collect();
        assert_eq!(names, ["Berry", "Grove", "Ocean", "Ember", "Iris"]);
        for pair in built_in() {
            for appearance in Appearance::ALL {
                let theme = pair.theme(appearance);
                assert_eq!(theme.appearance, appearance);
                let skin = theme.skin();
                // Text has to read on every surface it is drawn over.
                for palette in [skin.page, skin.sidebar] {
                    for surface in [palette.canvas, palette.surface1, palette.surface3] {
                        let ratio = color::contrast(surface, palette.text_primary);
                        assert!(ratio >= 4.5, "{} {appearance:?}: {ratio}", pair.name);
                    }
                }
            }
        }
    }

    #[test]
    fn light_and_dark_are_chosen_independently_and_status_colors_hold() {
        let mut themes = Themes::default();
        assert_eq!(
            themes.skin(Appearance::Dark),
            Skin::standard(Appearance::Dark)
        );
        let ocean = &built_in()[2];
        themes.choose(Appearance::Dark, Some(ocean.dark.id.clone()));
        let skin = themes.skin(Appearance::Dark);
        assert_eq!(skin.page.canvas, ocean.dark.colors.background.0);
        assert_eq!(skin.page.warning, mpx_tokens::DARK.warning);
        assert_eq!(
            themes.skin(Appearance::Light),
            Skin::standard(Appearance::Light)
        );
        // A light theme cannot be used for dark mode.
        themes.choose(Appearance::Dark, Some(ocean.light.id.clone()));
        assert!(themes.resolve(Appearance::Dark).is_none());
    }

    #[test]
    fn a_choice_saved_under_a_palettes_old_name_still_works() {
        let saved = r#"{"light":"builtin:t3-chat:light","dark":"builtin:t3-chat:dark"}"#;
        let themes: Themes = serde_json::from_str(saved).unwrap_or_default();
        for appearance in Appearance::ALL {
            let name = themes.resolve(appearance).map(|theme| theme.name.as_str());
            assert_eq!(name, Some("Berry"));
        }
    }

    #[test]
    fn installing_selects_and_removing_falls_back() {
        let mut themes = Themes::default();
        let mine = Theme {
            id: "mine".into(),
            ..built_in()[0].dark.clone()
        };
        assert_eq!(themes.install(vec![mine.clone()]), Ok(1));
        assert_eq!(themes.resolve(Appearance::Dark), Some(&mine));
        assert_eq!(themes.chosen(Appearance::Light), None);
        assert!(themes.install(vec![mine; MAX_SAVED]).is_err());
        assert_eq!(themes.saved.len(), 1);
        themes.remove("mine");
        assert_eq!(themes, Themes::default());
    }

    #[test]
    fn system_follows_the_device() {
        assert_eq!(Scheme::System.appearance(true), Appearance::Dark);
        assert_eq!(Scheme::System.appearance(false), Appearance::Light);
        assert_eq!(Scheme::Light.appearance(true), Appearance::Light);
    }
}
