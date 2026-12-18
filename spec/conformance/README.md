# Multiplex Protocol Conformance Specification

Golden protocol vectors and behavioral invariants shared across all Multiplex implementations:

- **TypeScript / Effect v4 (`packages/tear`, `packages/emulate`)**
- **Rust (`crates/mpx-protocol`, `crates/mpx-core-rs`)**
- **C11 (`packages/mpx-core`)**

## Rules

1. Every core implementation (Rust, C11, WASM) MUST load and pass `syncplay.vectors.json` with zero skipped cases.
2. `packages/emulate` MUST implement the server side independently (never importing client arbitration reducers).
3. Adding a new bug fix or minimized failing trace from `packages/tear` adds a vector here so all three runtimes lock down the regression simultaneously.

## Invariants Covered

- **SyncPlay arbitration**: Monotonic command counters, stale-ack rejection, self-echo suppression, paused vs playing drift reconciliation (soft rate-nudge between 40ms and 400ms, hard seek above 400ms), and interrupted seek replacement.
- **Lobby presence**: Sticky `everyonePresent` across observer-to-driver handoff, `AllInvitedPresent` vs `HostControlled` start policy.
- **Episode rotation**: Deterministic capability-based leader election (replacing v1 hardcoded device names), rank-staggered failover (`0ms`, `8000ms`, `16000ms`), and atomic `Playing(roomA, itemN) -> Playing(roomB, itemN+1)` swap.
- **Watch Together chat & reactions**: Ordered bounded room message log and ephemeral reaction bursts carried cleanly across all tiers including retro consoles.
