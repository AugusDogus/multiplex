# Watch Together conformance cases

Multiplex keeps people in a Watch Together room in step. The rules for that are written five times, once per language, and the files here are the cases all five must pass:

| Core       | Code                                 | Runs `syncplay.vectors.json`                                                    | Runs `room.vectors.json`                                                 |
| ---------- | ------------------------------------ | ------------------------------------------------------------------------------- | ------------------------------------------------------------------------ |
| TypeScript | `apps/web/src/client/syncplay`       | `apps/web/src/client/syncplay/arbiter.test.ts`                                  | `apps/web/src/client/syncplay/room.test.ts`                              |
| Rust       | `crates/mpx-core-rs`, `apps/desktop` | `crates/mpx-core-rs/tests/conformance.rs`                                       | `apps/desktop/src/syncplay_ws.rs`                                        |
| Kotlin     | `apps/android/core`                  | `apps/android/core/src/test/kotlin/gg/multiplex/core/ConformanceVectorsTest.kt` | `apps/android/core/src/test/kotlin/gg/multiplex/core/RoomVectorsTest.kt` |
| Swift      | `apps/apple/Sources/MultiplexCore`   | `apps/apple/Tests/MultiplexCoreTests/ConformanceVectorTests.swift`              | `apps/apple/Tests/MultiplexCoreTests/RoomVectorTests.swift`              |
| C11        | `packages/mpx-core`                  | `packages/mpx-core/tests/test_mpx_core.c`                                       | `packages/mpx-core/tests/test_mpx_core.c`                                |

- `syncplay.vectors.json`: one event for the state machine, and the state and action that must come out.
- `room.vectors.json`: a short script for a whole session. The server sends real `State` frames, and each step says what the client answers and where that leaves the room. Every client asks to be "alice", and `joinedAs` is the name the server gives it in `Hello`. It starts at `commandId` 0, paused at 0. An `answer` of `null` means that none is needed. Times and positions may be off by 1 ms, because some cores round to whole milliseconds.
- `playback-preferences.vectors.json` and `parity.contract.json` are about other things: the playback settings, and words and frames that no app may use.

`packages/tear` also runs `syncplay.vectors.json`, against a model of its own. `packages/emulate` plays the server and never imports client code.

`real-room-2026-12-28.json` is a recording of Plex's real server with two connections of one account, made on 28 December 2026. `room-15` and `room-16` are taken from it, with counters that start at 1. `room-17` is the same exchange with the names the other way round, and the rest of `claim-again` and `claim-timeout` follows from what it shows. `room-24` and `room-25` were seen in later rooms on the same day, which are not recorded here. The emulator's tests replay the whole recording and must announce the same changes. The numbers of the other cases follow from the rules below, and, for the network delay and the counters, from SyncPlay's own source ([`protocols.py`](https://github.com/Syncplay/syncplay/blob/master/syncplay/protocols.py), [`server.py`](https://github.com/Syncplay/syncplay/blob/master/syncplay/server.py)).

## Tried on the real server

On 28 December 2026 eleven sequences of quick commands ran in real rooms, with two connections of one account: skips, pause and play at once, commands from both at the same moment, and a connection that dropped and came back. With the rules below both ended together, and where they should, in all eleven. The code before them left five of the eleven in the wrong place.

Only the TypeScript core was used. The other four have not been in a real room with these rules, and stand on the shared cases alone.

## Adding a rule

1. Write the rule below, with a name.
2. Add a case with that name as its `rule`. All five cores read every case in the files, so nothing has to be registered.
3. Run the five test suites. A core that fails is wrong, or the rule is not clear yet.

`bun run check` fails when a rule below has no case, when a case names no rule below, or when a test file in the table no longer reads its cases. It cannot notice a rule that nobody wrote down here.

## Rules

A client's state is `confirmed` when the server has acknowledged it, and `claimed` while a command of its own waits for that.

- `newer-command`: a frame with a higher `commandId` is adopted, and the state is `confirmed`.
- `stale-command`: a frame with a lower `commandId` is ignored.
- `own-echo`: a frame with the claimed `commandId` that comes from this device confirms the claim and changes nothing else.
- `lost-claim`: a frame with the claimed `commandId` that comes from another device wins, and is adopted.
- `local-command`: a seek, pause or play on this device takes the next `commandId`, is `claimed`, and is sent to the room.
- `room-timeline`: the room moves at normal speed, also while this player is nudged. This is where the player is taken to be when its position is not measured.
- `drift-correction`: an adopted frame, and every frame that repeats a confirmed `commandId`, corrects the player. The drift is the room's position minus the player's.
  - When `paused` changes, and when paused with any drift: `hard_seek`.
  - Playing, up to 40 ms: `none`.
  - Playing, over 40 ms and up to 400 ms: `soft_nudge` at `clamp(1 + drift / 400 * 0.03, 0.97, 1.03)`.
  - Playing, over 400 ms: `hard_seek`.
- `network-delay`: a playing frame is as old as the network made it, so the delay is added to its position. A paused frame is taken as it is.
  - The round trip is the time since `ping.clientLatencyCalculation`, which the client stamped on its last answer.
  - The delay is `average / 2 + max(0, round trip - ping.serverRtt)`. The average keeps 0.85 of its old value for each new trip. An average of 0 counts as none, and the next trip replaces it.
  - A missing stamp, one from the future, one older than 60 seconds and a negative `serverRtt` measure nothing.
  - The last round trip goes back to the server as `ping.clientRtt`, once there is one above 0.
- `tick-answer`: every frame without a `commandId` is answered, which is every frame of the real server. The server adds network delay to the position it is told, so a client that repeats the server's own number makes the room run about 1% fast. A playing client answers with its measured position when that is within 400 ms of the room's, delay included. It answers with the room's position when paused, when nothing is measured, and when further off, so that one slow client does not drag the others back. A frame with a server counter is answered with that counter and the room's position, because the player has not moved there yet.
- `claim-counter`: in a frame without a `commandId`, `ignoringOnTheFly.client` is the server's receipt for a claim. It confirms the newest claim, and only when it has that claim's `commandId`. Until then the client answers, but its state stays as claimed. The server sends a change to everybody, also to whoever made it, so a frame with both counters whose `setBy` is this client is such a receipt too.
- `own-name`: a client goes by the name in the server's `Hello`, not by the one it asked for, wherever it asks whether something is its own. SyncPlay gives a name that is taken underscores, so the second device of one person is `alice_`, and `alice` is a peer to it. After a reconnect the server may still hold the lost connection, so the name can change every time.
- `peer-change`: in a frame without a `commandId`, any other `ignoringOnTheFly.server` above 0 means that somebody else changed playback. It takes the next `commandId` and wins over any claim, also when the frame carries a receipt for one. The claim is not sent again: the server has ignored it, and the peer was first.
- `claim-again`: after announcing a change to a client, the server ignores everything from it until the client sends the server counter back. A second command sent meanwhile is gone, without a receipt. So when a receipt for an older claim arrives with a server counter while a newer claim waits, the answer is the newest claim itself: its `commandId` as the client counter, its `paused`, its position as it is by now, `doSeek`, and the server counter. Its own receipt then confirms it.
- `claim-timeout`: a claim that has no receipt 2 seconds after it was last sent is given up, and the next tick is adopted like any other. That is what brings a client back whenever a command was lost, so it is never apart for much longer than 3 seconds. A frame that carries a `commandId` sets it. Otherwise the counter stays used, so that a late receipt is never taken for the next claim's.
- `lost-socket`: when the connection is lost, claims that were never confirmed are undone, back to the last confirmed state. Otherwise the state the server sends after a reconnect would look stale.
- `leader-election`: of the people present, those who can create a room come first, then the lowest `plexUserId`, then the lowest `deviceId`.

## Shared numbers

- `drift` in `syncplay.vectors.json` holds the numbers of `drift-correction`. `silentLink` in `room.vectors.json` says how long a connection may stay silent before the client asks for a sign of life, and how long it then waits before it gives the connection up. `unansweredClaim` is the time of `claim-timeout`. The tests of every core compare or use them.
- `rotation` holds the numbers for moving a room to its next episode. Rust, Kotlin and Swift read them.

## Where the apps differ

These are not rules, because the apps do not agree or only the emulator is concerned:

- Only the emulator puts a `commandId` in its frames. Consoles answer such a frame when it carries `ping.latencyCalculation`. The others answer it only when it carries a server counter.
- A receipt for the newest claim that names a peer in `setBy`, without a server counter: the desktop adopts the frame, the others confirm the claim and correct at the next tick.
