import { expect, test } from "bun:test";
import { Result } from "effect";
import { HttpStatusError, NetworkError } from "../client/errors";
import type { Unreached } from "./openAccount";
import type { Clock, Outcome } from "./reconnect";
import { isUnanswered, makeServerWatch } from "./serverWatch";

const lost = new NetworkError({ operation: "Read", url: "u", message: "No answer.", detail: "d" });
const status = (code: number) =>
  new HttpStatusError({ operation: "Read", url: "u", status: code, message: "No.", detail: "d" });
const failure: Unreached = { why: "Server", servers: [] };
const pause = () => Bun.sleep(0);

/** A clock moved by hand, and a server that answers what the test says. */
function setup() {
  let now = 0;
  const timers = new Set<{ at: number; fn: () => void }>();
  const clock: Clock = {
    now: () => now,
    after: (ms, fn) => {
      const timer = { at: now + ms, fn };
      timers.add(timer);
      return () => timers.delete(timer);
    },
  };
  const server = { answers: true, looks: 0, tries: 0, watched: new Set(["haus"]) };
  const heard: string[] = [];
  const watch = makeServerWatch<string>({
    isWatched: (id) => server.watched.has(id),
    answers: () => {
      server.looks += 1;
      return Promise.resolve(server.answers);
    },
    reopen: (): Promise<Outcome<string, Unreached>> => {
      server.tries += 1;
      return Promise.resolve(
        server.answers ? { kind: "Opened", value: "catalog" } : { kind: "Failed", failure },
      );
    },
    onOpened: (id, value) => heard.push(`opened ${id} ${value}`),
    onRejected: () => heard.push("rejected"),
    clock,
  });
  watch.onBack((id) => heard.push(`back ${id}`));
  const pass = async (ms: number) => {
    const until = now + ms;
    for (;;) {
      const next = [...timers].filter((t) => t.at <= until).toSorted((a, b) => a.at - b.at)[0];
      if (next === undefined) break;
      timers.delete(next);
      now = next.at;
      next.fn();
      // oxlint-disable-next-line no-await-in-loop
      await pause();
    }
    now = until;
  };
  const read = async (error?: NetworkError | HttpStatusError, id = "haus") => {
    watch.follow(id, Promise.resolve(error ? Result.fail(error) : Result.succeed("read")));
    await pause();
    await pause();
  };
  return { watch, server, heard, pass, read };
}

test("only silence and the server's own errors mean that it may be gone", () => {
  expect(isUnanswered(lost)).toBe(true);
  for (const code of [500, 502, 503, 504]) expect(isUnanswered(status(code))).toBe(true);
  for (const code of [400, 401, 403, 404, 429]) expect(isUnanswered(status(code))).toBe(false);
  expect(isUnanswered({ message: "Anything else" })).toBe(false);
});

test("a server that answers is never asked by itself", async () => {
  const { watch, server, pass, read } = setup();
  await read();
  await read(status(404));
  await pass(600_000);
  expect(server).toMatchObject({ looks: 0, tries: 0 });
  expect(watch.standing("haus").kind).toBe("Answers");
});

test("one lost request says nothing, and what is on screen is read once more", async () => {
  const { watch, server, heard, read, pass } = setup();
  const seen: string[] = [];
  watch.subscribe(() => seen.push(watch.standing("haus").kind));
  await read(lost);
  expect(server).toMatchObject({ looks: 1, tries: 0 });
  expect(seen).toEqual(["Doubted", "Answers"]);
  expect(heard).toEqual(["back haus"]);
  // One thing that always fails is not read over and over.
  await read(status(500));
  await read(status(500));
  expect(heard).toEqual(["back haus"]);
  await pass(61_000);
  await read(lost);
  expect(heard).toEqual(["back haus", "back haus"]);
});

test("a server that is gone is tried again further apart each time, until it is back", async () => {
  const { watch, server, heard, read, pass } = setup();
  server.answers = false;
  await read(lost);
  expect(watch.standing("haus")).toMatchObject({
    kind: "Gone",
    reaching: { failure, next: { kind: "Waiting", atMs: 3_000 } },
  });
  // Every other read that fails now is the same news.
  await read(lost);
  expect(server).toMatchObject({ looks: 1, tries: 1 });
  await pass(3_000);
  await pass(5_999);
  expect(server.tries).toBe(2);
  server.answers = true;
  await pass(1);
  expect(watch.standing("haus").kind).toBe("Answers");
  expect(heard).toEqual(["opened haus catalog", "back haus"]);
  await pass(600_000);
  expect(server.tries).toBe(3);
});

test("a page that is read meanwhile shows that it is back, so nobody waits for the next try", async () => {
  const { watch, server, heard, read } = setup();
  server.answers = false;
  await read(lost);
  server.answers = true;
  await read();
  await pause();
  expect(heard).toEqual(["opened haus catalog", "back haus"]);
  expect(watch.standing("haus").kind).toBe("Answers");
});

test("a read that takes long has the server looked at before it fails", async () => {
  const { watch, server, pass } = setup();
  server.answers = false;
  watch.follow("haus", new Promise(() => {}));
  await pass(4_999);
  expect(server.looks).toBe(0);
  await pass(1);
  await pause();
  expect(watch.standing("haus").kind).toBe("Gone");
});

test("a server that is only slow has nothing read twice for it", async () => {
  const { watch, server, heard, pass } = setup();
  watch.follow("haus", new Promise(() => {}));
  await pass(5_000);
  await pause();
  expect(server.looks).toBe(1);
  expect(watch.standing("haus").kind).toBe("Answers");
  expect(heard).toEqual([]);
});

test("a server that no page is on is left alone", async () => {
  const { watch, server, heard, read, pass } = setup();
  server.answers = false;
  await read(lost, "cabin");
  expect(server.looks).toBe(0);
  server.watched.add("cabin");
  await read(lost, "cabin");
  expect(watch.standing("cabin").kind).toBe("Gone");
  server.watched.delete("cabin");
  watch.leaveUnwatched();
  expect(watch.standing("cabin").kind).toBe("Answers");
  await pass(600_000);
  expect(server.tries).toBe(1);
  expect(heard).toEqual([]);
});

test("the tries of the start count too, and pages that failed meanwhile are read again", async () => {
  const { watch, server, heard, read } = setup();
  watch.starting("haus", () => undefined);
  expect(watch.standing("haus").kind).toBe("Doubted");
  await read(lost);
  expect(server.looks).toBe(0);
  watch.show("haus", { slow: false, failure, next: { kind: "Trying" } });
  expect(watch.standing("haus").kind).toBe("Gone");
  watch.started("haus");
  expect(watch.standing("haus").kind).toBe("Answers");
  expect(heard).toEqual(["back haus"]);
  // A start that goes well has nothing read twice.
  watch.starting("haus", () => undefined);
  await read();
  watch.started("haus");
  expect(heard).toEqual(["back haus"]);
});

test("a page can wait to hear whether the server is there", async () => {
  const { watch, server } = setup();
  server.answers = false;
  watch.follow("haus", Promise.resolve(Result.fail(lost)));
  await Promise.resolve();
  expect(await watch.settled("haus")).toBe("Gone");
  expect(await watch.settled("cabin")).toBe("Answers");
});

test("a film that waits has its server looked for every three seconds, whichever server it is", async () => {
  const { watch, server, heard, pass } = setup();
  server.answers = false;
  // No page is on this one.
  const ended = watch.of("attic").wait();
  await pause();
  await pause();
  expect(watch.standing("attic").kind).toBe("Gone");
  const { looks } = server;
  await pass(60_000);
  // The tries themselves stay as far apart as ever.
  expect(server.looks - looks).toBeGreaterThanOrEqual(19);
  expect(server.tries).toBeLessThanOrEqual(6);
  server.answers = true;
  await pass(3_000);
  expect(heard).toEqual(["opened attic catalog", "back attic"]);
  ended();
  const after = server.looks;
  await pass(60_000);
  expect(server.looks).toBe(after);
});
