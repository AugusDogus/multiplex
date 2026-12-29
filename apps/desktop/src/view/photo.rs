//! A photo in the whole window, with its place among the others and the way to them.
use mpx_tokens::TypeRole;
use rune::{El, Icon, col, el, icon, text};

use super::{
    ART, PILL, PRESS_SCALE, a, browse::wanted, c, controls::Art, font, icons::*, note, spinner,
};
use crate::{
    artwork::{ArtSlot, ArtSource},
    metadata::Metadata,
    state::{DesktopState, PhotoView},
    tokens::{space, veil},
};

const BUTTON: f32 = space::XL + space::SM;
const PAD: f32 = space::XL;

fn art_key(photo: &Metadata) -> String {
    format!("photo:{}", photo.rating_key)
}

/// The photo as large as a window needs it, from its own file.
fn picture(s: &DesktopState, photo: &Metadata) -> Art {
    let file = photo.media.first().and_then(|media| media.part());
    let Some(path) = file.or(photo.thumb.as_deref()) else {
        return Art::Missing(&ICON_IMAGE);
    };
    wanted(
        s,
        &art_key(photo),
        mpx_protocol::MediaKind::Photo,
        ArtSlot::Backdrop,
        path,
        ArtSource::Server,
    )
}

pub(super) fn screen(s: &DesktopState, view: &PhotoView) -> El {
    let fill = || el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0));
    let root = el()
        .key("multiplex-root")
        .role("main")
        .label("Photo")
        .w_full()
        .h_full()
        .fill(c(ART.canvas));
    let Some(photo) = view.shown() else {
        return root;
    };
    // The ones beside it are there already when the viewer turns to them.
    for beside in [false, true].into_iter().filter_map(|on| view.beside(on)) {
        let _ = picture(s, beside);
    }
    let shown = match picture(s, photo) {
        Art::Image(pixels) => fill()
            .key("photo")
            .role("img")
            .label(photo.title.clone())
            .pixels_fit(&pixels, rune::SurfaceFit::Fit),
        Art::Loading if s.art.has_failed(&art_key(photo), ArtSlot::Backdrop) => {
            fill().center().px(PAD * 4.0).child(
                note("This photo did not load. The server may not answer, or cannot read the file. Multiplex asks again in half a minute.")
                    .key("photo-failed")
                    .role("alert")
                    .align(rune::Align::Center),
            )
        }
        Art::Loading => fill().center().child(
            spinner(space::XL * 2.0)
                .role("status")
                .label(format!("Loading {}", photo.title))
                .color(c(ART.text_primary)),
        ),
        Art::Missing(glyph) => fill()
            .center()
            .child(icon(glyph, space::XL * 3.0).color(c(ART.text_tertiary))),
    };
    let (number, count) = view.place();
    let turn = |key: &'static str, label: &'static str, glyph, forward: bool| {
        view.beside(forward).map(|_| {
            let side = Some(space::LG);
            let button = round(key, label, glyph, move |s| s.turn_photo(forward))
                .fill(a(ART.canvas, veil::GLASS));
            el().pin(
                side.filter(|_| !forward),
                Some(0.0),
                side.filter(|_| forward),
                Some(0.0),
            )
            .w(BUTTON)
            .center()
            .child(button)
        })
    };
    root.child(shown)
        .child(
            col()
                .pin(Some(PAD), Some(PAD), None, None)
                .max_w(space::XL * 30.0)
                .gap(space::XS)
                .inert()
                .child(
                    text(photo.title.clone())
                        .key("photo-title")
                        .role("heading")
                        .font(font(TypeRole::Title, 200.0))
                        .color(c(ART.text_primary))
                        .truncate(),
                )
                .children((count > 1).then(|| {
                    text(format!("{number} of {count}"))
                        .key("photo-place")
                        .role("status")
                        .font(font(TypeRole::Caption, 0.0))
                        .color(a(ART.text_primary, 0.7))
                })),
        )
        .child(
            round(
                "photo-close",
                "Close",
                &ICON_CLOSE,
                DesktopState::close_photo,
            )
            .pin(None, Some(space::LG), Some(space::LG), None),
        )
        .children(turn(
            "photo-previous",
            "Previous photo",
            &ICON_CHEVRON_LEFT,
            false,
        ))
        .children(turn("photo-next", "Next photo", &ICON_CHEVRON_RIGHT, true))
}

fn round(
    key: &'static str,
    label: &'static str,
    glyph: &'static Icon,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    el().key(key)
        .role("button")
        .label(label)
        .help(label)
        .focusable(true)
        .on_press(press)
        .size(BUTTON, BUTTON)
        .radius(PILL)
        .center()
        .hover(a(ART.text_primary, veil::RAISED))
        .press_scale(PRESS_SCALE)
        .child(icon(glyph, space::LG + space::XS).color(c(ART.text_primary)))
}
