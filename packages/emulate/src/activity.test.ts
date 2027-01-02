import { afterEach, beforeEach, expect, test } from "bun:test";
import { Schema as S } from "effect";
import { startEmulator } from "./index";

let server: ReturnType<typeof startEmulator>;
beforeEach(() => {
  server = startEmulator(0, { fixture: "stress" });
});
afterEach(async () => {
  await server.stop();
});

const ask = (path: string, token: string, init: RequestInit = {}) =>
  fetch(new URL(path, server.url), {
    ...init,
    headers: {
      "X-Plex-Token": token,
      "X-Plex-Client-Identifier": "tv",
      "X-Plex-Device-Name": "Kitchen",
      "X-Plex-Product": "Multiplex",
    },
  });
const Token = S.Struct({ authToken: S.NonEmptyString });
const tokenOf = async (answer: Promise<Response>) =>
  S.decodeUnknownSync(Token)(await (await answer).json()).authToken;
async function signIn() {
  const pin = await ask("/api/v2/pins", "", { method: "POST" });
  const { id } = S.decodeUnknownSync(S.Struct({ id: S.Int }))(await pin.json());
  return tokenOf(ask(`/emulate/pins/${id}/approve`, "", { method: "POST" }));
}
const managed = (token: string) =>
  tokenOf(ask("/api/v2/home/users/user-1999999999/switch?pin=1234", token, { method: "POST" }));

const History = S.Struct({
  MediaContainer: S.Struct({
    size: S.Int,
    totalSize: S.Int,
    Metadata: S.optionalKey(
      S.Array(
        S.Struct({
          historyKey: S.String,
          title: S.String,
          ratingKey: S.optionalKey(S.String),
          librarySectionID: S.String,
          viewedAt: S.Int,
          accountID: S.Int,
        }),
      ),
    ),
  }),
});
async function history(token: string, query = "") {
  const answer = await ask(`/status/sessions/history/all?sort=viewedAt:desc${query}`, token);
  const { MediaContainer } = S.decodeUnknownSync(History)(await answer.json());
  return { total: MediaContainer.totalSize, rows: MediaContainer.Metadata ?? [] };
}

test("the history is newest first, in pages, and narrows by person, library, title and time", async () => {
  const token = await signIn();
  const all = await history(token);
  expect(all.rows).toHaveLength(all.total);
  const times = all.rows.map(({ viewedAt }) => viewedAt);
  expect(times).toEqual(times.toSorted((a, b) => b - a));
  expect(all.rows.some(({ ratingKey }) => ratingKey === undefined)).toBe(true);

  const second = await history(token, "&X-Plex-Container-Start=50&X-Plex-Container-Size=50");
  expect(second).toEqual({ total: all.total, rows: all.rows.slice(50, 100) });
  expect(await history(token, "&X-Plex-Container-Start=900")).toEqual({
    total: all.total,
    rows: [],
  });

  const since = times[30] ?? 0;
  const narrowed = [
    ["&accountID=81", all.rows.filter(({ accountID }) => accountID === 81)],
    ["&librarySectionID=2", all.rows.filter(({ librarySectionID }) => librarySectionID === "2")],
    [`&viewedAt%3E=${since}`, all.rows.slice(0, 31)],
    ["&metadataItemID=101", all.rows.filter(({ ratingKey }) => ratingKey === "101")],
  ] as const;
  for (const [query, rows] of narrowed) {
    expect(rows.length).toBeGreaterThan(0);
    // oxlint-disable-next-line no-await-in-loop
    expect(await history(token, query)).toEqual({ total: rows.length, rows });
  }
  expect((await ask("/status/sessions/history/all?accountID=me", token)).status).toBe(400);
});

test("only the owner hears of other people", async () => {
  const owner = await signIn();
  const other = await managed(owner);
  const statuses = (path: string) =>
    Promise.all(
      // Nobody here owns the shared server.
      [owner, other, `archive.${owner}`].map(async (token) => (await ask(path, token)).status),
    );
  expect(await statuses("/status/sessions")).toEqual([200, 403, 403]);
  expect(await statuses("/accounts")).toEqual([200, 403, 403]);
  expect((await history(other)).total).toBe(0);
  expect((await history(`archive.${owner}`)).total).toBe(0);
});

test("whoever plays is listed until they stop, and a title seen to its end is in the history", async () => {
  const token = await signIn();
  const report = (state: string, time: number) =>
    ask(`/:/timeline?ratingKey=102&state=${state}&time=${time}&duration=120000`, token);
  const playing = async () => (await ask("/status/sessions", token)).json();
  expect(await playing()).toEqual({ MediaContainer: { size: 0 } });
  await report("paused", 30_000);
  expect(await playing()).toMatchObject({
    MediaContainer: {
      size: 1,
      Metadata: [
        {
          ratingKey: "102",
          viewOffset: 30_000,
          User: { id: "1" },
          Player: { title: "Kitchen", product: "Multiplex", state: "paused" },
        },
      ],
    },
  });
  const before = await history(token);
  // A mark is no viewing.
  await ask("/:/scrobble?identifier=com.plexapp.plugins.library&key=101", token);
  expect((await history(token)).total).toBe(before.total);
  await report("stopped", 119_000);
  expect(await playing()).toEqual({ MediaContainer: { size: 0 } });
  const after = await history(token);
  expect(after.total).toBe(before.total + 1);
  expect(after.rows[0]).toMatchObject({ ratingKey: "102", accountID: 1 });
});

test("viewers can be made up until the next list leaves them out", async () => {
  const token = await signIn();
  const watch = (viewers: unknown) =>
    ask("/emulate/watching", "", { method: "POST", body: JSON.stringify(viewers) });
  const viewer = { account: 81, ratingKey: "213", offset: 60_000, converts: ["audio"], kbps: 4200 };
  expect((await watch([viewer])).ok).toBe(true);
  expect(await (await ask("/status/sessions", token)).json()).toMatchObject({
    MediaContainer: {
      Metadata: [
        {
          User: { id: "81", title: "Sam & Jo" },
          Session: { bandwidth: 4200, location: "lan" },
          TranscodeSession: { videoDecision: "copy", audioDecision: "transcode" },
        },
      ],
    },
  });
  expect((await watch([{ ...viewer, ratingKey: "nothing" }])).status).toBe(400);
  expect((await watch([])).ok).toBe(true);
  expect(await (await ask("/status/sessions", token)).json()).toEqual({
    MediaContainer: { size: 0 },
  });
});
