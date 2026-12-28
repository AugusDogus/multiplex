import { afterEach, expect, spyOn, test } from "bun:test";
import { Effect, Result, Schema as S } from "effect";
import { ClientIdentity } from "./config";
import { requestJson } from "./http";
import { Problem } from "./problem";

const server = new URL("https://10-0-0-2.abc.plex.direct:32400/library/metadata/9?X-Plex-Token=t");
const ask = (url: URL) =>
  Effect.runPromise(
    Effect.result(
      requestJson("Load /library/metadata/9", url, S.Struct({ size: S.Int }), {
        identity: ClientIdentity.make("problem"),
      }),
    ),
  );
let answer = spyOn(globalThis, "fetch");
afterEach(() => answer.mockRestore());
function answers(reply: () => Promise<Response>) {
  answer = spyOn(globalThis, "fetch").mockImplementation(Object.assign(reply, fetch));
}

/** What only a developer reads: statuses, addresses, paths, JSON and the names of exceptions. */
const technical = /HTTP|\d{3}|[a-z]+:\/\/|\/library|[{}<>]|TypeError|JSON|CORS/;

test("a failed request says it in plain words and keeps the rest for the details", async () => {
  const replies: readonly (readonly [() => Promise<Response>, string])[] = [
    [() => Promise.reject(new TypeError("Failed to fetch")), "TypeError: Failed to fetch"],
    ...[400, 401, 403, 404, 429, 500, 503].map(
      (status) =>
        [
          () => Promise.resolve(new Response('{"error":"Unknown path"}', { status })),
          `HTTP ${status}: {"error":"Unknown path"}`,
        ] as const,
    ),
    [() => Promise.resolve(new Response("<html>")), "not JSON"],
    [() => Promise.resolve(Response.json({ size: "x" })), "unexpected shape"],
  ];
  for (const [reply, detail] of replies) {
    answers(reply);
    // One after the other: they share the stub.
    // oxlint-disable-next-line no-await-in-loop
    const result = await ask(server);
    if (Result.isSuccess(result)) throw new Error("the request should have failed");
    const { text, details } = Problem.of(result.failure);
    expect(text).toStartWith("The Plex server ");
    expect(text).not.toMatch(technical);
    expect(details).toContain(detail);
    expect(details).toStartWith("Load /library/metadata/9");
    expect(details).not.toContain("X-Plex-Token=t");
  }
});

test("plex.tv is called Plex", async () => {
  answers(() => Promise.resolve(new Response("", { status: 500 })));
  const result = await ask(new URL("https://clients.plex.tv/api/v2/pins"));
  expect(Result.isFailure(result) && result.failure.message).toStartWith("Plex has a problem");
});

test("a problem says what failed first and what is still true last", () => {
  const error = { message: "Plex did not answer.", detail: "HTTP 500" };
  expect(Problem.of(error, { before: "It was not saved.", after: "Playback continues." })).toEqual({
    text: "It was not saved. Plex did not answer. Playback continues.",
    details: "HTTP 500",
  });
  expect(Problem.all([])).toBeUndefined();
  expect(Problem.all([Problem.say("One."), Problem.of(error)])).toEqual({
    text: "One. Plex did not answer.",
    details: "HTTP 500",
  });
});
