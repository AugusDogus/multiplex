# Watch Together conformance cases

Multiplex keeps people in a Watch Together room in step. The rules for that are written five times, once per language, and the files here are the cases all five must pass:

| Core       | Code                                 | Runs `syncplay.vectors.json`                                                    | Runs `room.vectors.json`                                                 | Runs `succession.vectors.json`                                                 | Runs `standstill.vectors.json`                                                 |
| ---------- | ------------------------------------ | ------------------------------------------------------------------------------- | ------------------------------------------------------------------------ | ------------------------------------------------------------------------------ | ------------------------------------------------------------------------------ |
| TypeScript | `apps/web/src/client/syncplay`       | `apps/web/src/client/syncplay/arbiter.test.ts`                                  | `apps/web/src/client/syncplay/room.test.ts`                              | `apps/web/src/client/syncplay/successionVectors.test.ts`                       | `apps/web/src/client/syncplay/standstill.test.ts`                              |
| Rust       | `crates/mpx-core-rs`, `apps/desktop` | `crates/mpx-core-rs/tests/conformance.rs`                                       | `apps/desktop/src/syncplay_ws.rs`                                        | `crates/mpx-core-rs/tests/succession.rs`                                       | `crates/mpx-core-rs/tests/standstill.rs`                                       |
| Kotlin     | `apps/android/core`                  | `apps/android/core/src/test/kotlin/gg/multiplex/core/ConformanceVectorsTest.kt` | `apps/android/core/src/test/kotlin/gg/multiplex/core/RoomVectorsTest.kt` | `apps/android/core/src/test/kotlin/gg/multiplex/core/SuccessionVectorsTest.kt` | `apps/android/core/src/test/kotlin/gg/multiplex/core/StandstillVectorsTest.kt` |
| Swift      | `apps/apple/Sources/MultiplexCore`   | `apps/apple/Tests/MultiplexCoreTests/ConformanceVectorTests.swift`              | `apps/apple/Tests/MultiplexCoreTests/RoomVectorTests.swift`              | `apps/apple/Tests/MultiplexCoreTests/SuccessionVectorTests.swift`              | `apps/apple/Tests/MultiplexCoreTests/StandstillVectorTests.swift`              |
| C11        | `packages/mpx-core`                  | `packages/mpx-core/tests/test_mpx_core.c`                                       | `packages/mpx-core/tests/test_mpx_core.c`                                | `packages/mpx-core/tests/test_mpx_succession.c`                                | not yet                                                                        |

- `syncplay.vectors.json`: one event for the state machine, and the state and action that must come out.
- `room.vectors.json`: a short script for a whole session. The server sends real `State` frames, and each step says what the client answers and where that leaves the room. Every client asks to be "alice", and `joinedAs` is the name the server gives it in `Hello`. It starts at `commandId` 0, paused at 0. An `answer` of `null` means that none is needed. Times and positions may be off by 1 ms, because some cores round to whole milliseconds.
- `succession.vectors.json`: how a room goes on to its next episode. The first groups ask one question each. `openVectors` and `startVectors` are played on a clock that starts at 0:
  - `openVectors`: `listed` says when a room of somebody else appears in the list, and `members` who is in the current room by now, the viewer included. A room that the client makes is called `mine`, has `startsAt` 1000, and is in the list from then on. With `refusesOthers`, Plex refuses every room for somebody who is not in `friends`. Requests take no time.
  - `startVectors`: `events` say who sits in the new room from when on, and when the room plays because somebody else started it. `startsAtMs` is when this client starts it, or `null` when it does not.
- `standstill.vectors.json`: what a client hears of a room, on a clock that starts at 0: `room` is the room as the client knows it from then on, `seats` who is in it and what each has said about being ready, with `null` for nothing. `back` asks where the room goes when the client's own picture is there again after its server was gone. `null` means that it stays where it is.
- `playback-preferences.vectors.json` and `parity.contract.json` are about other things: the playback settings, and words and frames that no app may use.

`packages/tear` also runs `syncplay.vectors.json`, against a model of its own. `packages/emulate` plays the server and never imports client code.

`real-room-2026-12-28.json` is a recording of Plex's real server with two connections of one account, made on 28 December 2026. `room-15` and `room-16` are taken from it, with counters that start at 1. `room-17` is the same exchange with the names the other way round, and the rest of `claim-again` and `claim-timeout` follows from what it shows. `room-24` and `room-25` were seen in later rooms on the same day, which are not recorded here. The emulator's tests replay the whole recording and must announce the same changes. The numbers of the other cases follow from the rules below, and, for the network delay and the counters, from SyncPlay's own source ([`protocols.py`](https://github.com/Syncplay/syncplay/blob/master/syncplay/protocols.py), [`server.py`](https://github.com/Syncplay/syncplay/blob/master/syncplay/server.py)).

## Tried on the real server

On 28 December 2026 eleven sequences of quick commands ran in real rooms, with two connections of one account: skips, pause and play at once, commands from both at the same moment, and a connection that dropped and came back. With the rules below both ended together, and where they should, in all eleven. The code before them left five of the eleven in the wrong place.

Only the TypeScript core was used. The other four have not been in a real room with these rules, and stand on the shared cases alone.

## Adding a rule

1. Write the rule below, with a name.
2. Add a case with that name as its `rule`. The cores in the table read every case in a file, so nothing has to be registered. "not yet" in the table means that a core does not run a file so far.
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
- `standstill`: the room's clock runs on also when nobody has a picture, as when the one server that all of them watch from is stopped. Nobody should miss what it passes then.
  - A client whose own server was gone, and whose picture is there again, takes the room back to where it was when the last seat lost its picture. It does that with an ordinary seek (`local-command`), which Plex's own apps follow like any other, before it says that it is ready. Whoever comes back after that finds a seat with a picture, and joins it where the room is.
  - Only when every seat in the room, its own included, has said that it is not ready (`Set.ready` with `false`), and nobody has said anything else for `standsMs`. After a jump everybody loads for a moment, and that is no standstill.
  - Otherwise somebody may be watching, and the room stays where it is: nobody is waited for. A seat that has said nothing counts as watching. So does every one of Plex's own apps, which say that they are ready once and never take it back while they load. With one of them in the room nothing changes.
  - When the room moves by more than `movedMs` between two looks at it, somebody has moved it. It counts anew from there. A paused room waits by itself and is left alone.
- `leader-election`: of the people present, those who can create a room come first, then the lowest `plexUserId`, then the lowest `deviceId`.

### Going on to the next episode

The item of a Plex room never changes, so the next episode gets a room of its own, with the same people invited. Nobody is in charge: every client works out by itself, from what all of them see, who does what. That only works when all of them have the same rules, or two apps make two rooms.

- `going-seat`: a seat goes on by itself when its name is JSON and has a `deviceName` that is "Multiplex" or begins with "Multiplex" and a space, whichever of our apps it is. Plex's own apps, plain names and names without a `deviceName` stay, and are only invited. The account of a seat is its `userID`, as a string or as a number. Underscores at the end of a name do not belong to the JSON.
- `turn-order`: the seats that go on by themselves, this one included, have an order: first those whose account made the current room, then the others. Within both, the whole names are compared as text, underscores included, a name before any longer one that begins with it. The first has turn 0. A room's maker is `createdBy`, or else the first of its `users`.
- `next-room`: a room of the list is the next one when its `sourceUri` names the same server and the same key, with or without the library part, when it is not the current room, and when its `startsAt` is not before that of the current room. A room without `startsAt` counts.
- `next-room-twins`: when there are several, the oldest by `startsAt` is taken, and of those of one second the one with the lowest `id`. Rooms made by this viewer, by the maker of the current room or by one of its `users` come before all others. The rest of the rooms made by those people are twins, and every client leaves them.
- `next-room-made`: with turn `n`, a client looks at the list at once and every `lookMs`, for `n * turnMs`, and once more right after. If a look finds the next room, it takes that. If none does, it makes the room for everybody who is in the current one by now. Play Now counts as turn 0. After making one while others go on by themselves, and after finding one while two or more others do, it looks once more `settleMs` later, and takes what `next-room-twins` says then. A look that fails counts as one that found nothing, except the last one before making the room: then none is made, and the viewer is told.
- `next-room-refused`: when Plex refuses the room (a 4xx answer other than 401 and 429), somebody in it is probably no friend of this viewer. For each other seat that goes on by itself, the client looks for `turnMs` more, because that seat may be allowed to. Then it makes the room for those who are friends, and says who was left out. Any other failure is told to the viewer, who stays in the current room.
- `room-complete`: the new room is complete when every awaited seat is in it, and every other seat in it that goes on by itself is ready. The awaited ones are those that had a turn in the old room. Underscores at the end of a name do not count here, because the connection to the old room can still hold the name.
- `next-room-start`: a client waits until its own player is ready, then at most `comeMs` for the room to be complete, then at most `graceMs` for those who came to be ready. Then it takes its turn by `turn-order` among the seats in the new room, waits `startMs` for each seat before it, and starts the room from 0. It stops as soon as the room plays.

## Shared numbers

- `drift` in `syncplay.vectors.json` holds the numbers of `drift-correction`. `silentLink` in `room.vectors.json` says how long a connection may stay silent before the client asks for a sign of life, and how long it then waits before it gives the connection up. `unansweredClaim` is the time of `claim-timeout`. The tests of every core compare or use them.
- `times` in `succession.vectors.json` holds the times of the rules for going on.
- `rotation` holds the numbers for moving a room to its next episode. Rust, Kotlin and Swift read them.

## Where the apps differ

These are not rules, because the apps do not agree or only the emulator is concerned:

- Only the emulator puts a `commandId` in its frames. Consoles answer such a frame when it carries `ping.latencyCalculation`. The others answer it only when it carries a server counter.
- A receipt for the newest claim that names a peer in `setBy`, without a server counter: the desktop adopts the frame, the others confirm the claim and correct at the next tick.
