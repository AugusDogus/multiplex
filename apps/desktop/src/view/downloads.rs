//! Videos saved on this device.
use mpx_tokens::TypeRole;
use rune::{El, col, icon, row, text};

use super::{
    ART, a,
    browse::{INSET, scroller},
    c,
    controls::{Art, Tone, art_box, button, enabled, progress_bar},
    font, format_minutes,
    icons::*,
    kind_icon, note, remaining_time, spinner,
};
use crate::{
    artwork::ArtSlot,
    downloads::Saved,
    state::DesktopState,
    tokens::{self, palette as p, space, veil},
};

pub(super) fn page(s: &DesktopState) -> El {
    scroller(
        col()
            .key("multiplex-downloads")
            .role("region")
            .label("Downloads")
            .w_full()
            .px(INSET)
            .child(list(s)),
    )
}

/// The transfer in progress, then every saved video.
pub(super) fn list(s: &DesktopState) -> El {
    let mut list = col().w_full().gap(space::SM);
    if let Some(transfer) = &s.downloads.transfer {
        let control = transfer.control.clone();
        let percent = transfer.step.percent;
        let server = s.server_name.as_deref().unwrap_or("the server");
        let state = if transfer.step.is_waiting {
            format!("{percent}%, goes on once {server} answers")
        } else {
            format!("{percent}%")
        };
        let ink = p().accent;
        list = list.child(
            col()
                .key("download-transfer")
                .role("status")
                .label(format!("Downloading {}, {state}", transfer.title))
                .w_full()
                .gap(space::SM)
                .padding(space::MD)
                .radius(tokens::tile_radius())
                .fill(c(p().surface1))
                .border(space::LINE, a(p().text_primary, veil::SOFT))
                .child(
                    row()
                        .w_full()
                        .items_center()
                        .gap(space::MD)
                        .child(icon(&ICON_DOWNLOAD, space::LG).color(c(p().text_secondary)))
                        .child(title(&transfer.title).grow(1.0).min_w(0.0))
                        .child(note(state).shrink_by(0.0))
                        .child(button(
                            "cancel-download",
                            "Cancel",
                            None,
                            Tone::Secondary,
                            move |_| control.cancel(),
                        )),
                )
                .child(progress_bar(
                    percent,
                    row()
                        .w_full()
                        .radius(space::XS)
                        .fill(a(p().text_primary, veil::SOFT)),
                    ink,
                )),
        );
    } else if s.downloads.rows.is_empty() {
        list = list.child(note(
            "No saved videos for this profile and server. Download a movie or episode from its More menu.",
        ));
    }
    if s.downloads.verifying.is_some() {
        list = list.child(
            row()
                .role("status")
                .label("Verifying video")
                .child(spinner(space::LG).color(c(p().text_secondary))),
        );
    }
    list.children(
        s.downloads
            .rows
            .iter()
            .enumerate()
            .map(|(i, saved)| download(s, i, saved)),
    )
}

fn title(line: &str) -> El {
    text(line.to_owned())
        .font(font(TypeRole::Caption, 100.0))
        .color(c(p().text_primary))
        .truncate()
}

fn download(s: &DesktopState, i: usize, saved: &Saved) -> El {
    let play = saved.key.clone();
    let delete = play.clone();
    let resume = saved.resume();
    let (label, time) = if resume > 0 {
        ("Resume", remaining_time(saved.duration, resume))
    } else {
        ("Play", format_minutes(saved.duration))
    };
    let art = s
        .art
        .loaded(&saved.key, ArtSlot::Tile)
        .map_or(Art::Missing(kind_icon(saved.kind)), Art::Image);
    let w = space::XL * 2.0;
    let watched = crate::metadata::percent(resume, saved.duration);
    let mut poster = art_box(&art, w, w * 1.5);
    if watched > 0 {
        poster = poster.child(progress_bar(
            watched,
            row()
                .pin(Some(0.0), None, Some(0.0), Some(0.0))
                .fill(a(ART.canvas, veil::TRACK)),
            ART.accent,
        ));
    }
    row()
        .key(format!("download-{i}"))
        .role("group")
        .label(saved.title.clone())
        .w_full()
        .items_center()
        .gap(space::MD)
        .padding(space::MD)
        .radius(tokens::tile_radius())
        .fill(c(p().surface1))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .child(poster)
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::XS)
                .child(title(&saved.title))
                .child(note(time)),
        )
        .child(enabled(
            button(
                format!("play-download-{i}"),
                label,
                Some(&ICON_PLAY),
                Tone::Primary,
                move |s| s.play_download(&play),
            ),
            s.downloads.verifying.is_none(),
        ))
        .child(button(
            format!("delete-download-{i}"),
            "Delete",
            Some(&ICON_TRASH),
            Tone::Secondary,
            move |s| s.delete_download(&delete),
        ))
}
