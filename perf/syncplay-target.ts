import type { SyncPlaySession } from "../apps/web/src/client/syncplay/session";
import { Together } from "../apps/web/src/client/together";
import { startEmulator } from "../packages/emulate/src/index";
import { run, signIn } from "./viewer";

const emulator = startEmulator(0);
const origin = emulator.url.origin;
const host = await signIn(origin, "host");
const guests = await Promise.all(["guest-1", "guest-2"].map((name) => signIn(origin, name)));
const server = await run(host.client.discover(host.session));
const movie = { ratingKey: "101", key: "/library/metadata/101", durationMs: 120_000 };
const bursts = 192;

export function start() {
  return new URL("/emulate/status", origin).href;
}

function observe(peer: SyncPlaySession) {
  let chats = 0;
  let reactions = 0;
  peer.subscribe((event) => {
    if (event.kind === "Chat") chats++;
    if (event.kind === "Reaction") reactions++;
  });
  return () =>
    run(
      peer.waitUntil("playback and social fan-out", () => {
        const state = peer.state();
        return (
          chats === bursts &&
          reactions === bursts &&
          state.paused &&
          state.commandId === 3 * bursts &&
          state.authority.kind === "Confirmed"
        );
      }),
    );
}

async function burst(leader: SyncPlaySession, author: SyncPlaySession, index: number) {
  const position = 1000 + index * 500;
  await run(leader.setPaused(false, position));
  await run(leader.seek(position + 250));
  await run(leader.setPaused(true, position + 250));
  await run(author.sendChat(`Scene ${index}`));
  await run(author.react("popcorn"));
  if (index % 8 === 0) {
    await Promise.all([
      run(host.client.page(server, "1", { start: 0, size: 60, sort: "addedAt:desc" })),
      run(host.client.timeline(server, { ...movie, state: "paused", timeMs: position + 250 })),
    ]);
  }
}

async function roomStorm() {
  const { client, session } = host;
  const room = await run(
    client.rooms.create(session, {
      title: "First Light",
      sourceUri: Together.sourceUri(server.machineIdentifier, movie.key),
    }),
  );
  const peers: SyncPlaySession[] = [];
  try {
    const leader = await run(client.syncplay(session, room, { chatMax: 64 }));
    peers.push(leader);
    await Promise.all(
      guests.map(async (guest) => {
        const joined = await run(guest.client.rooms.join(guest.session, room.id));
        peers.push(await run(guest.client.syncplay(guest.session, joined, { chatMax: 64 })));
      }),
    );

    const observers = peers.map(observe);
    let frames = 0;
    for (let i = 0; i < bursts; i++) {
      const author = peers[i % peers.length];
      if (!author) throw new Error("Missing SyncPlay peer");
      // Each play/seek/pause must advance the previous command ID in this room.
      // oxlint-disable-next-line no-await-in-loop
      await burst(leader, author, i);
      // Count application sends only. Heartbeats and server fan-out are independent.
      frames += 5;
    }
    await Promise.all(observers.map((wait) => wait()));
    return frames;
  } finally {
    for (const peer of peers) peer.close();
    await run(client.rooms.remove(session, room.id));
  }
}

export async function storm() {
  const rooms = await Promise.all(Array.from({ length: 8 }, roomStorm));
  return { rooms: rooms.length, frames: rooms.reduce((sum, frames) => sum + frames, 0) };
}

export async function verifyCleanup() {
  const rooms = await run(host.client.rooms.list(host.session));
  if (rooms.length)
    throw new Error(`${rooms.length} Watch Together rooms still open after cleanup`);
}

export function stop() {
  return emulator.stop();
}
