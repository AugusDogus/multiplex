# Multiplex Protocol Conformance Specification

Golden protocol vectors and behavioral invariants shared across all five Multiplex client runtimes:

- **TypeScript (`apps/web`, `packages/tear`, `packages/emulate`)**
- **Rust (`crates/mpx-protocol`, `crates/mpx-core-rs`, `apps/desktop`)**
- **C11 (`packages/mpx-core`)**
- **Kotlin (`apps/android/:core`)**
- **Swift 6 (`apps/apple/Sources/MultiplexCore`)**

## Rules

1. Every core implementation MUST load and pass all 12 vectors in `syncplay.vectors.json` with zero skipped cases, asserting exact `accepted`, `commandId`, `paused`, `positionMs`, `action`, and `playbackRate`.
2. `packages/emulate` MUST implement the server side independently (never importing client arbitration reducers).
3. Adding a new bug fix or minimized failing trace from `packages/tear` adds a vector here so all five runtimes lock down the regression simultaneously.

## SyncPlay Arbitration & Drift Contract (v2.1.0)

- **Authority states**: `confirmed` (server-acknowledged state) vs `claimed` (optimistic local command awaiting server resolution).
  - If `incoming.commandId < current.commandId`: reject as stale (`accepted: false, action: "none"`).
  - If `incoming.commandId == current.commandId`:
    - When `authority == "claimed"` and `incoming.fromDeviceId == localDeviceId`: confirm authority (`authority = "confirmed"`), suppress echo (`accepted: false, action: "none"`).
    - When `authority == "claimed"` and `incoming.fromDeviceId != localDeviceId`: local lost the tie-break; adopt winning remote state (`authority = "confirmed"`, `accepted: true`) and reconcile playback!
    - When `authority == "confirmed"`: treat as a server heartbeat; measure drift against `localPositionMs` (or projected timeline if omitted) and emit `none`, `soft_nudge`, or `hard_seek`!
  - If `incoming.commandId > current.commandId`: adopt as `confirmed` and reconcile playback.
- **Drift reconciliation**:
  - When `paused` changes OR (`paused == true` and `abs(driftMs) > 0`): emit `hard_seek` at `playbackRate = 1.0`.
  - When playing and `abs(driftMs) <= 40`: emit `none` at `playbackRate = 1.0`.
  - When playing and `40 < abs(driftMs) <= 400`: emit `soft_nudge` with proportional rate `clamp(1.0 + (driftMs / 400.0) * 0.03, 0.97, 1.03)`.
  - When playing and `abs(driftMs) > 400`: emit `hard_seek` at `playbackRate = 1.0`.
- **Leader election**: Capability-first (`canCreateRoom` desc), then `plexUserId` asc, then `deviceId` asc, filtering to `isPresent == true`.
- **Social ring**: Bounded deduplicated chat ring by message `id`, plus bounded ephemeral reaction bursts.
