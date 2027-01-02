//! One member of a cast: their picture, their name, and what they are in on this server.
use mpx_protocol::MediaKind;
use mpx_tokens::TypeRole;
use rune::{El, TextStyle, col, row, text};

use super::{
    browse::{Context, INSET, POSTER_W, face, rail, rails_skeleton, scroller, title_tile},
    c, failure, font, heading, note, tight,
};
use crate::{
    state::{DesktopState, Load, Page},
    tokens::{palette as p, space},
};

const GAP: f32 = space::XL + space::SM;
const FACE: f32 = space::XL * 5.0 + space::SM;

fn name_style() -> TextStyle {
    tight(TextStyle::new(
        (font(TypeRole::Display, 0.0).size * 0.9).round(),
        600.0,
    ))
}

pub(super) fn page(s: &DesktopState, width: f32) -> El {
    let Some(Page::Person {
        name,
        thumb,
        found,
        load,
        ..
    }) = s.page()
    else {
        return col();
    };
    let inset = |body: El| row().w_full().px(INSET).child(body);
    let header = inset(
        row()
            .w_full()
            .items_center()
            .gap(space::XL)
            .child(face(s, name, thumb.as_deref(), FACE))
            .child(
                text(name.clone())
                    .key("person-name")
                    .role("heading")
                    .shrink()
                    .min_w(0.0)
                    .wrap()
                    .font(name_style())
                    .color(c(p().text_primary)),
            ),
    );
    let rows = found.rows();
    let body = match load {
        _ if !rows.is_empty() => rows
            .into_iter()
            .enumerate()
            .map(|(i, (title, items))| {
                let tiles = items.iter().enumerate();
                let tiles = tiles.map(|(j, item)| title_tile(s, (i, j), item, Context::Browse));
                rail(
                    s,
                    &format!("person-{i}"),
                    title,
                    heading(title),
                    tiles.collect(),
                    POSTER_W,
                    (width, INSET),
                )
            })
            .collect(),
        _ if *load == Load::Loading || s.awaited_server().is_some() => vec![rails_skeleton(
            s,
            &format!("what {name} is in"),
            MediaKind::Movie,
            width,
            GAP,
        )],
        Load::Ready | Load::Loading => {
            let server = s.server_name.as_deref().unwrap_or("This server");
            vec![inset(note(format!(
                "{server} has nothing with {name} in it."
            )))]
        }
        Load::Failed(error) => {
            let why = format!("What {name} is in could not be shown. {error}");
            vec![inset(failure(
                &why,
                "retry-person",
                DesktopState::retry_person,
            ))]
        }
    };
    scroller(
        col()
            .key("person-page")
            .role("region")
            .label(name.clone())
            .w_full()
            .pt(space::SM)
            .gap(GAP)
            .child(header)
            .children(body),
    )
}
