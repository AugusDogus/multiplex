use super::*;
use crate::state::{Mode, Palette};

#[test]
fn search_shortcuts_respect_text_entry_and_help_captures_keys() {
    use rune::{KeyEvent, Mods};
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    rt.state.mode = Mode::Snapshot;
    rt.state.server_name = Some("Plex".into());
    rt.frame(0.);
    for (key, mods) in [
        (Key::Command('k'), Mods::CMD),
        (Key::Text("k".into()), Mods::CTRL),
        (Key::Text("/".into()), Mods::NONE),
    ] {
        rt.key(KeyEvent { key, mods });
        rt.frame(0.);
        assert_eq!(rt.state.search_palette().map(Palette::query), Some(""));
        rt.ime(rune::Ime::Commit("?".into()));
        rt.frame(0.);
        assert_eq!(rt.state.search_palette().map(Palette::query), Some("?"));
        rt.state.handle_key(&Key::Escape);
    }
    let help = Key::Text("?".into());
    for dismiss in [Key::Escape, help.clone()] {
        rt.key(KeyEvent {
            key: help.clone(),
            mods: Mods::SHIFT,
        });
        rt.frame(0.);
        assert!(rt.find("keyboard-shortcuts").is_some());
        rt.state.handle_key(&Key::Text("m".into()));
        assert!(!rt.state.muted);
        rt.key(KeyEvent {
            key: dismiss,
            mods: Mods::NONE,
        });
        rt.frame(0.);
        assert!(rt.find("keyboard-shortcuts").is_none());
    }
    rt.state.handle_key(&Key::Text("m".into()));
    assert!(rt.state.muted);
}

#[test]
fn arrow_keys_move_through_rows_and_grids() {
    let rows = TileRows::Rows(vec![0, 3, 0, 1]);
    let step = |from, key| rows.step(from, &key, 1);
    assert_eq!(step(None, Key::Down), Some((1, 0)));
    assert_eq!(step(Some((1, 2)), Key::Right), Some((1, 2)));
    assert_eq!(step(Some((1, 2)), Key::Down), Some((3, 0)));
    assert_eq!(step(Some((3, 0)), Key::Up), Some((1, 0)));
    let grid = TileRows::Grid(8);
    let step = |i, key| grid.step(Some((0, i)), &key, 3).map(|(_, i)| i);
    assert_eq!(step(1, Key::Down), Some(4));
    // Six and seven are the short last row.
    assert_eq!(step(5, Key::Down), Some(7));
    assert_eq!(step(7, Key::Down), Some(7));
    assert_eq!(step(1, Key::Up), Some(1));
    assert_eq!(TileRows::Grid(0).step(None, &Key::Right, 3), None);
}
