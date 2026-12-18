//! Multiplex v2 Rune desktop client entrypoint.
//!
//! Interactive launch: `cargo run -p mpx-desktop`
//! Headless snapshot:  `cargo run -p mpx-desktop -- --snap multiplex.png --tree tree.json --scene room --settle`

fn main() {
    rune::run(mpx_desktop::build_app_spec());
}
