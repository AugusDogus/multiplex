# Multiplex v2

Client-direct Plex and Watch Together platform built from first principles for agent-driven development, verification, and cross-platform parity.

## Architecture

- **Zero mandatory backend**: Every client authenticates directly against `plex.tv` (PIN / `plex.tv/link`), discovers and plays from Plex Media Server (`*.plex.direct` / LAN), and syncs Watch Together over `together.plex.tv` and `syncplay.plex.tv`.
- **Optional companion (`apps/companion`)**: Hosted at `multiplex.gg` and self-hostable alongside Plex for rich link unfurls, scoped guest flows, and optional retro-console LAN assist.
- **Protocol spec and golden traces (`spec/conformance/`)**: Single source of truth for Plex auth, discovery, playback intent, Movies, TV, Live TV, Music, Photos, and Watch Together (SyncPlay).
- **Agent control plane (`rat-stack`)**: Effect v4 + Bun packages (`packages/capability`, `packages/emulate`, `packages/tear`, `apps/cli`) exposing one typed capability surface across CLI, HTTP, and MCP.
- **TV design (`spec/design/tv.md`)**: One 10-foot structure for Apple TV, Android TV and consoles, with each platform's own focus, menus, text entry and buttons.
- **Design tokens (`spec/tokens/multiplex.tokens.json`, `packages/tokens`)**: One DTCG JSON source compiled to CSS, Swift, Kotlin, Rust (Rune), and C11 (`mpx_tokens.h`), gated by Tier 1 to Tier 4 capability profiles.
- **Client cores (`crates/mpx-core-rs`, `packages/mpx-core`, plus native TS/Kotlin/Swift cores)**: Deterministic state machines (Rust native/WASM-ready for Desktop, pure C11 for consoles, and idiomatic native TS/Kotlin/Swift cores for Web, Android, and Apple), all verified against one golden conformance suite (`spec/conformance/syncplay.vectors.json`).
- **Console engine (`packages/mpx-core`, `apps/consoles/`)**: Pure C11 zero-malloc core, GPU draw-list engine and 480i/1080p host visual oracle, with an app for each of 12 consoles (Dreamcast, GameCube, Wii, PS2, Original Xbox, PS3, Xbox 360, Switch, PS4, PS5, Xbox One, Xbox One X). These are full clients held to the same design and parity as the others, not scaffolds. Most sign in, browse and play in emulators (Xbox One on Windows). PS5 has only drawn its interface in one, and Xbox 360 only compiles. None has run on a real console yet. `apps/consoles/README.md` has the state of each. A call that a console cannot serve returns `MPX_ERR_UNSUPPORTED`.
- **Legacy v1 reference**: Preserved immutably at git tag `archive/v1-legacy`. Inspect with `git show archive/v1-legacy:<path>`.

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
- **Review loops**: Run `sol-loop` on everyday PRs and `council` (Claude Opus 5.5, GPT-6.3 Astra, Gemini 4 Neon on high) on major milestones.
