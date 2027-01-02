import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import { awaitedToken, makeServerAccess, withAccess, withAccessNow } from "./access";
import type { VerifiedServer } from "./discovery";

const haus = fromPartial<VerifiedServer>({ machineIdentifier: "haus", accessToken: awaitedToken });

test("what is asked of a server waits until plex.tv has given its token", async () => {
  const access = makeServerAccess();
  const asked = Effect.runPromise(withAccess({ access }, haus));
  expect(withAccessNow({ access }, haus)).toBe(haus);
  access.tell([{ machineIdentifier: "haus", accessToken: "hauses-own" }]);
  expect((await asked).accessToken).toBe("hauses-own");
  expect(withAccessNow({ access }, haus).accessToken).toBe("hauses-own");
  // Nobody else waits, and a server without a token is no such server.
  const open = { ...haus, accessToken: "" };
  expect(await Effect.runPromise(withAccess({ access }, open))).toBe(open);
});

test("another profile never gets the token of the one before", async () => {
  const access = makeServerAccess();
  access.tell([{ machineIdentifier: "haus", accessToken: "annas" }]);
  access.forget();
  const asked = Effect.runPromise(withAccess({ access }, haus));
  access.tell([{ machineIdentifier: "haus", accessToken: "bens" }]);
  expect((await asked).accessToken).toBe("bens");
});
