//! Videos saved on this device, as posters like those of a library.
use mpx_protocol::MediaKind;
use mpx_tokens::TypeRole;
use rune::{El, col, el, icon, row, text};

use super::{
    ART, PILL, a,
    browse::{self, GAP, INSET, POSTER_W, columns, hover_layer, play_disc, poster_h, scroller},
    c,
    controls::{Art, Tone, art_box, button, card_shadow, floating, icon_button, square_button},
    font,
    icons::*,
    kind_icon, note, spinner,
};
use crate::{
    artwork::{ArtSlot, ArtSource},
    downloads::{About, Saved},
    metadata::file_size,
    state::{DesktopState, Failed, Transfer},
    tokens::{palette as p, space, veil, with_palette},
};

/// Three posters beside each other, for the list over the page that waits for a server.
pub(super) const DIALOG_W: f32 = (POSTER_W + GAP) * 3.0 - GAP + space::XL * 2.0;

pub(super) fn page(s: &DesktopState, width: f32) -> El {
    scroller(
        col()
            .key("multiplex-downloads")
            .role("region")
            .label("Downloads")
            .w_full()
            .px(INSET)
            .child(list(s, width - INSET * 2.0)),
    )
}

/// The one on its way, those that did not arrive, then every saved video.
pub(super) fn list(s: &DesktopState, width: f32) -> El {
    let downloads = &s.downloads;
    let is_empty =
        downloads.rows.is_empty() && downloads.transfer.is_none() && downloads.failed.is_empty();
    if is_empty && s.is_arriving() && !downloads.is_known() {
        let (across, w) = columns(width + INSET * 2.0);
        let tile = (across, w, poster_h(MediaKind::Movie, w));
        return browse::tiles_skeleton(s, "your downloads", tile, (space::XL, GAP));
    }
    if is_empty {
        return note(
            "No saved videos for this profile and server. Download a movie or episode from its More menu.",
        );
    }
    let (_, w) = columns(width + INSET * 2.0);
    let rows = downloads.rows.iter().enumerate();
    row()
        .w_full()
        .flex_wrap()
        .items_start()
        .gaps(space::XL, GAP)
        .children(downloads.transfer.as_ref().map(|t| on_its_way(s, t, w)))
        .children(
            downloads
                .failed
                .iter()
                .enumerate()
                .map(|(i, failed)| not_here(s, i, failed, w)),
        )
        .children(rows.map(|(i, saved)| here(s, i, saved, w)))
}

/// Its poster: the one kept beside the video, or the server's.
fn poster(s: &DesktopState, key: &str, kind: MediaKind, about: &About, w: f32) -> El {
    let slot = ArtSlot::Tile;
    let kept = s.downloads.posters.loaded(key, slot);
    let art = match (kept.or_else(|| s.art.loaded(key, slot)), &about.poster) {
        (Some(pixels), _) => Art::Image(pixels),
        (None, Some((art_key, path))) if !s.art.has_failed(art_key, slot) => {
            browse::wanted(s, art_key, kind, slot, path, ArtSource::Server)
        }
        _ => Art::Missing(kind_icon(kind)),
    };
    art_box(&art, w, poster_h(kind, w))
}

/// Darkens a poster under what is said on it.
fn dimmed(sign: El) -> El {
    el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .center()
        .fill(a(ART.canvas, veil::GLASS))
        .child(sign.color(c(ART.text_primary)))
}

fn words(title: &str, line: El) -> El {
    col()
        .w_full()
        .gap(space::LINE * 3.0)
        .child(
            text(title.to_owned())
                .font(font(TypeRole::Caption, 100.0))
                .color(c(p().text_primary))
                .truncate(),
        )
        .child(line.font(font(TypeRole::Overline, 0.0)))
}

fn heading<'a>(about: &'a About, title: &'a str) -> &'a str {
    if about.heading.is_empty() {
        title
    } else {
        &about.heading
    }
}

fn joined(parts: [Option<String>; 2]) -> String {
    parts.into_iter().flatten().collect::<Vec<_>>().join(" · ")
}

fn on_its_way(s: &DesktopState, transfer: &Transfer, w: f32) -> El {
    let Transfer {
        wanted,
        step,
        control,
    } = transfer;
    let percent = format!("{}%", step.percent);
    let line = match file_size(step.size) {
        Some(size) => format!("{percent} of {size}"),
        None => percent.clone(),
    };
    let server = s.server_name.as_deref().unwrap_or("the server");
    let waits = step
        .is_waiting
        .then(|| format!("Goes on once {server} answers"));
    let state = joined([Some(line.clone()), waits.clone()]);
    let control = control.clone();
    let art = poster(s, &wanted.key, wanted.kind, &wanted.about, w)
        .child(dimmed(text(percent).font(font(TypeRole::Title, 200.0))))
        .children(browse::poster_progress(step.percent));
    col()
        .key("download-transfer")
        .role("status")
        .label(format!("Downloading {}, {state}", wanted.title))
        .w(w)
        .gap(space::SM)
        .child(card_shadow(art))
        .child(words(heading(&wanted.about, &wanted.title), note(line)))
        .children(waits.map(|waits| note(waits).font(font(TypeRole::Overline, 0.0))))
        .child(
            button(
                "cancel-download",
                "Cancel",
                None,
                Tone::Secondary,
                move |_| control.cancel(),
            )
            .w_full(),
        )
}

fn not_here(s: &DesktopState, i: usize, failed: &Failed, w: f32) -> El {
    let Failed { wanted, why } = failed;
    let (again, forget) = (wanted.key.clone(), wanted.key.clone());
    let art = poster(s, &wanted.key, wanted.kind, &wanted.about, w)
        .child(dimmed(icon(&ICON_ALERT, space::XL)));
    col()
        .key(format!("failed-download-{i}"))
        .role("group")
        .label(format!("{} was not downloaded. {why}", wanted.title))
        .w(w)
        .gap(space::SM)
        .child(card_shadow(art))
        .child(words(
            heading(&wanted.about, &wanted.title),
            note(why.clone()),
        ))
        .child(
            row()
                .w_full()
                .gap(space::SM)
                .child(
                    button(
                        format!("retry-download-{i}"),
                        "Try Again",
                        None,
                        Tone::Secondary,
                        move |s| s.download_again(&again),
                    )
                    .grow(1.0),
                )
                .child(square_button(
                    format!("forget-download-{i}"),
                    "Remove",
                    &ICON_CLOSE,
                    move |s| s.forget_download(&forget),
                )),
        )
}

fn here(s: &DesktopState, i: usize, saved: &Saved, w: f32) -> El {
    let key = format!("download-{i}");
    let (open, play, delete) = (saved.key.clone(), saved.key.clone(), saved.key.clone());
    let resume = saved.resume();
    let does = if resume > 0 { "Resume" } else { "Play" };
    let verifying = s.downloads.verifying.as_ref().map(|(key, _)| key);
    let mut art = poster(s, &saved.key, saved.kind, &saved.about, w).children(
        browse::poster_progress(crate::metadata::percent(resume, saved.duration)),
    );
    if verifying == Some(&saved.key) {
        art = art.child(
            dimmed(spinner(space::XL))
                .role("status")
                .label("Verifying video"),
        );
    } else if verifying.is_none() {
        art = art
            .child(hover_layer(&key).child(play_disc(
                format!("play-{key}"),
                format!("{does} {}", saved.title),
                false,
                move |s| s.play_download(&play),
            )))
            .child(with_palette(ART, || {
                floating(
                    icon_button(
                        format!("delete-{key}"),
                        format!("Delete {}", saved.title),
                        &ICON_TRASH,
                        move |s| s.delete_download(&delete),
                    )
                    .size(space::XL + space::XS, space::XL + space::XS)
                    .pin(None, Some(space::SM), Some(space::SM), None)
                    .group_opacity(0.0, 1.0)
                    .group_focus_within(key.clone()),
                    PILL,
                )
            }));
    }
    let line = joined([saved.about.detail.clone(), file_size(saved.size)]);
    browse::tile(
        key,
        format!("{}, {line}", saved.title),
        art,
        w,
        heading(&saved.about, &saved.title),
        &[line],
    )
    .on_press(move |s: &mut DesktopState| s.open_download(&open))
}
