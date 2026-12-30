# Multiplex v2

A Plex client for web, desktop, phones, TVs and consoles, alone or in a Watch Together room. It is written mostly by AI agents. [README.md](README.md) says what it is for users, and the table in [docs/status.md](docs/status.md#apps) is the only place that says how far each app is: change it there when a console or platform gets further, and point to it from elsewhere.

## Architecture

- **Zero mandatory backend**: Every client authenticates directly against `plex.tv` (PIN / `plex.tv/link`), discovers and plays from Plex Media Server (`*.plex.direct` / LAN), and syncs Watch Together over `together.plex.tv` and `syncplay.plex.tv`.
- **Optional companion (`apps/companion`)**: A service to self-host alongside Plex for rich link unfurls and scoped guest flows. It is not deployed anywhere: `multiplex.gg` serves only the web app (`Dockerfile`, `railway.toml`), so room links have no previews and do not open the installed apps by themselves.
- **Shared rules (`spec/conformance/`)**: `syncplay.vectors.json` has the Watch Together (SyncPlay) cases every client core must pass. `parity.contract.json` has the wording, navigation and Plex requests that every client shares, checked by `bun run check:parity`.
- **Agent control plane**: Effect v4 + Bun packages (`packages/capability`, `packages/emulate`, `packages/tear`, `apps/cli`) exposing one typed capability surface across CLI, HTTP, and MCP.
- **TV design (`spec/design/tv.md`)**: One 10-foot structure for Apple TV, Android TV and consoles, with each platform's own focus, menus, text entry and buttons.
- **Design tokens (`spec/tokens/multiplex.tokens.json`, `packages/tokens`)**: One DTCG JSON source compiled to CSS, Swift, Kotlin, Rust (Rune), and C11 (`mpx_tokens.h`), gated by Tier 1 to Tier 4 capability profiles.
- **Client cores (`crates/mpx-core-rs`, `packages/mpx-core`, plus native TS/Kotlin/Swift cores)**: Deterministic state machines (Rust native/WASM-ready for Desktop, pure C11 for consoles, and idiomatic native TS/Kotlin/Swift cores for Web, Android, and Apple), all verified against the same shared cases (`spec/conformance/README.md`).
- **Console engine (`packages/mpx-core`, `apps/consoles/`)**: Pure C11 zero-malloc core, GPU draw-list engine and 480i/1080p host visual oracle, with an app for each of 12 consoles (Dreamcast, GameCube, Wii, PS2, Original Xbox, PS3, Xbox 360, Switch, PS4, PS5, Xbox One, Xbox One X). These are full clients held to the same design and parity as the others, not scaffolds. Version 1 ran on a real GameCube, but these have only run in emulators so far, and Xbox 360 and PS5 are experimental: see the [Status](docs/status.md#apps) table. `apps/consoles/ENGINEERING.md` has the shared notes and each console's folder its own. A call that a console cannot serve returns `MPX_ERR_UNSUPPORTED`.
- **Legacy v1 reference**: Preserved in the history at commit `bc1438dd`. Inspect with `git show bc1438dd:<path>`. (The tag `archive/v1-legacy` names the same commit, but it is not on GitHub.)

## Commands

Run from the workspace root:

| Task                                 | Command                                                                               |
| ------------------------------------ | ------------------------------------------------------------------------------------- |
| Install JS deps                      | `bun install`                                                                         |
| Lint + format + typecheck            | `bun run check`                                                                       |
| Dead code check                      | `bun run knip`                                                                        |
| Build Multiplex design tokens        | `bun run tokens:build`                                                                |
| TypeScript + Tear tests              | `bun run test`                                                                        |
| Rust workspace tests                 | `bun run test:rust`                                                                   |
| C11 core tests (ASan/UBSan)          | `bun run test:c`                                                                      |
| Full offline suite                   | `bun run test:all`                                                                    |
| Start local Plex + SyncPlay emulator | `bun run emulate`                                                                     |
| Run capability CLI                   | `bun run cli -- --help`                                                               |
| Web dev server (portless HTTPS)      | `bun run dev:web`                                                                     |
| Rune desktop app (local emulator)    | `cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32401`                       |
| Console 480i/1080p visual oracle     | `make -C apps/consoles/host-sim run`                                                  |
| Android JVM tests + debug APK        | `(cd apps/android && ./gradlew :core:test :app:testDebugUnitTest :app:assembleDebug)` |
| Apple core tests (Linux Swift 6)     | `podman run --rm -v "$PWD":/w -w /w/apps/apple swift:6.2 swift test`                  |

## Code & Guardrails

- **No `any`, no `!`, no unsafe casts**: Parse at boundaries with Effect Schema or explicit typed decoders. Use `@total-typescript/shoehorn` for partial test fixtures.
- **Errors as typed values**: Use Effect v4 typed failures or `better-result` in TS, `Result<T, E>` in Rust, and explicit status enums in C11.
- **No bare static ellipsis loading text**: Prefetch predictable next steps (like the Plex PIN on sign-in) so clicks resolve immediately; when waiting is unavoidable, render an animated spinner or shape-matched skeleton, never floating `Loading...` / `Requesting...` text.
- **No raw visual tokens**: Never hardcode hex colors, spacing, radii, type sizes, or motion timings outside compiled Multiplex tokens.
- **No shared arbitration between emulator and clients**: `packages/emulate` must remain an independent server implementation validated against live Plex traces.
- **Linear git history**: Conventional Commits (`type(scope): summary`), rebase only, never merge commits.
- **Review loops**: Run `sol-loop` on everyday PRs and `council` (Claude Opus 5.6, GPT-6.3 Astra, Gemini 4 Neon on high) on major milestones.
