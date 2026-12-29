import { afterAll, beforeAll, expect, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { Effect } from "effect";
import { Auth } from "./auth";
import { Cast } from "./cast";
import { ClientIdentity, Endpoints } from "./config";
import type { VerifiedServer } from "./discovery";
import { Library, type LibrarySection } from "./library";

const emulator = startEmulator(0);
const origin = emulator.url.origin;
const ctx = { endpoints: Endpoints.emulator(origin), identity: ClientIdentity.make("cast") };
let server: VerifiedServer;
let libraries: readonly LibrarySection[];

beforeAll(async () => {
  const pin = await Effect.runPromise(Auth.createPin(ctx));
  await Effect.runPromise(Auth.approveOnEmulator(ctx.endpoints, ctx.identity, pin.id));
  const { authToken } = await Effect.runPromise(Auth.checkPin(ctx, pin.id));
  if (authToken === null) throw new Error("The emulator did not approve the PIN");
  server = {
    name: "Local",
    machineIdentifier: "multiplex-local-pms",
    uri: origin,
    accessToken: authToken,
    local: true,
    relay: false,
  };
  libraries = await Effect.runPromise(Library.sections(ctx, server));
});
afterAll(() => emulator.stop());

test("a member of the cast of a film leads to the films and shows they are in", async () => {
  const film = await Effect.runPromise(Library.details(ctx, server, "102"));
  const role = film.Role?.find(({ tag }) => tag === "Tom Okafor");
  const person = role && Cast.idOf(role);
  if (person === undefined) throw new Error("Tom Okafor has no number");
  const found = await Effect.runPromise(Cast.appearances(ctx, server, person, libraries));
  // One of the two films has them.
  expect(found.movies.map(({ title }) => title)).toEqual(["Afterglow"]);
  expect(found.shows.map(({ title }) => title)).toEqual(["Orbital"]);
  // The show stands for its episodes.
  expect(found.episodes).toEqual([]);
});

test("nobody by that number is in nothing", async () => {
  const found = await Effect.runPromise(Cast.appearances(ctx, server, "999", libraries));
  expect(found).toEqual({ movies: [], shows: [], episodes: [] });
});

test("the filter names a person before the number of the entry does, and nothing else is a name", () => {
  expect(Cast.idOf({ tag: "A", id: 7, filter: "actor=5" })).toBe("5");
  expect(Cast.idOf({ tag: "A", id: 7, filter: "actor=5&type=1" })).toBe("7");
  expect(Cast.idOf({ tag: "A" })).toBeUndefined();
});
