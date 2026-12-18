# Multiplex v2

Client-direct Plex and Watch Together platform built from first principles for agent-driven development, verification, and cross-platform parity.

## Architecture

- **Zero mandatory backend**: Every client authenticates directly against `plex.tv` (PIN / `plex.tv/link`), discovers and plays from Plex Media Server (`*.plex.direct` / LAN), and syncs Watch Together over `together.plex.tv` and `syncplay.plex.tv`.
- **Optional companion (`apps/companion`)**: Hosted at `multiplex.gg` and self-hostable alongside Plex for rich link unfurls, scoped guest flows, and optional retro-console LAN assist.
- **Protocol spec and golden traces (`spec/conformance/`)**: Single source of truth for Plex auth, discovery, playback intent, Movies, TV, Live TV, Music, Photos, and Watch Together (SyncPlay + chat + reactions).
- **Agent control plane (`rat-stack`)**: Effect v4 + Bun packages (`packages/capability`, `packages/emulate`, `packages/tear`, `apps/cli`) exposing one typed capability surface across CLI, HTTP, and MCP.
- **Design tokens (`spec/tokens/multiplex.tokens.json`, `packages/tokens`)**: One DTCG JSON source compiled to CSS, Swift, Kotlin, Rust (Rune), and C11 (`mpx_tokens.h`), gated by Tier 1 to Tier 4 capability profiles.
- **Modern client core (`crates/mpx-protocol`, `crates/mpx-core-rs`)**: Pure deterministic Rust state machine compiled to Native (Rune Desktop, Xbox One/X), UniFFI (Swift iOS/tvOS, Kotlin Android), and WASM (Web SPA).
- **Console engine (`packages/mpx-core`)**: Pure C11 zero-malloc core and hardware GPU draw-list engine shared across all 11 consoles (GameCube, Wii, PS2, Original Xbox, PS3, Xbox 360, Switch, PS4, PS5, Xbox One, Xbox One X).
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
| Rune desktop app (local emulator)    | `cargo run -p mpx-desktop -- --emulator http://127.0.0.1:32499`                       |
| Console 480i/1080p visual oracle     | `make -C apps/consoles/host-sim run`                                                  |
| Android JVM tests + debug APK        | `(cd apps/android && ./gradlew :core:test :app:testDebugUnitTest :app:assembleDebug)` |
| Apple core tests (Linux Swift 6)     | `podman run --rm -v "$PWD":/w -w /w/apps/apple swift:6.2 swift test`                  |

## Code & Guardrails

- **No `any`, no `!`, no unsafe casts**: Parse at boundaries with Effect Schema or explicit typed decoders. Use `@total-typescript/shoehorn` for partial test fixtures.
- **Errors as typed values**: Use Effect v4 typed failures or `better-result` in TS, `Result<T, E>` in Rust, and explicit status enums in C11.
- **No raw visual tokens**: Never hardcode hex colors, spacing, radii, type sizes, or motion timings outside compiled Multiplex tokens.
- **No shared arbitration between emulator and clients**: `packages/emulate` must remain an independent server implementation validated against live Plex traces.
- **Linear git history**: Conventional Commits (`type(scope): summary`), rebase only, never merge commits.
- **Review loops**: Run `sol-loop` on everyday PRs and `council` (Claude Opus 5.5, GPT-6.3 Astra, Gemini 4 Neon on high) on major milestones.
