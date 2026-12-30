import { expect, test } from "bun:test";
import { Schema as S } from "effect";
import { makePageDisk } from "./pageDisk";
import { testPages } from "./testPages";

/** The tabs of one browser. */
function browser() {
  const { kept, now, store } = testPages();
  /** The app in a tab, as it opens. */
  async function tab(owner = "anna", limit = 1_000) {
    const waiting: (() => void)[] = [];
    const disk = makePageDisk({
      owner,
      store,
      limit,
      secrets: () => ["secret"],
      now: () => (now.ms += 1),
      later: (run) => {
        waiting.push(run);
        return () => {};
      },
    });
    const titles = disk.of("haus").shelf("titles", S.Struct({ title: S.String }));
    await Bun.sleep(0);
    return {
      disk,
      titles,
      waiting,
      settle: async () => {
        for (const run of waiting.splice(0)) run();
        await Bun.sleep(0);
      },
    };
  }
  return { kept, now, tab };
}

const film = (title: string) => ({ title });

test("what a page had is there after a reload, once, and only on its own server", async () => {
  const { tab } = browser();
  const first = await tab();
  first.titles.put("1", film("Afterglow"));
  await first.settle();
  const { disk, titles } = await tab();
  const elsewhere = disk.of("cabin").shelf("titles", S.Struct({ title: S.String }));
  expect(elsewhere.take("1")).toBeUndefined();
  expect(titles.take("1")).toEqual(film("Afterglow"));
  expect(titles.take("1")).toBeUndefined();
});

test("many changes are one write", async () => {
  const { tab, now, kept } = browser();
  const { titles, waiting, settle } = await tab();
  for (let index = 0; index < 50; index++) titles.put(String(index % 5), film(`Film ${index}`));
  expect(waiting).toHaveLength(1);
  expect(now.writes).toBe(0);
  await settle();
  expect(now.writes).toBe(1);
  expect(kept.rows.size).toBe(5);
});

test("the longest unused go first when there is too much", async () => {
  const { tab, kept } = browser();
  const { titles, settle } = await tab("anna", 1_000);
  for (const key of ["1", "2", "3", "4"]) {
    titles.put(key, film("x".repeat(230)));
    // oxlint-disable-next-line no-await-in-loop
    await settle();
  }
  titles.use("1");
  await settle();
  titles.put("5", film("x".repeat(230)));
  await settle();
  expect([...kept.rows.keys()].map((id) => id.split("\n")[2]).toSorted()).toEqual(["1", "4", "5"]);
});

test("nobody gets what another account or profile had", async () => {
  const { tab, kept } = browser();
  const anna = await tab("anna");
  anna.titles.put("1", film("Afterglow"));
  await anna.settle();
  const ben = await tab("ben");
  expect(ben.titles.take("1")).toBeUndefined();
  expect(kept.rows.size).toBe(0);
  // Her tab is still open, and writes nothing among his.
  anna.titles.put("2", film("Solstice"));
  await anna.settle();
  expect(kept.rows.size).toBe(0);
  expect(kept.owner).toBe("ben");
});

test("a token is never written, wherever it is", async () => {
  const { tab, kept } = browser();
  const { titles, settle } = await tab();
  titles.put("1", film("Afterglow"));
  await settle();
  titles.put("1", film("/photo?key=secret"));
  titles.put("2", film("/photo?x-plex-token=other"));
  titles.put("secret", film("Solstice"));
  await settle();
  expect(kept.rows.size).toBe(0);
});

test("what does not parse is dropped, and the rest is there", async () => {
  const { tab, kept } = browser();
  const first = await tab();
  for (const key of ["1", "2", "3"]) first.titles.put(key, film(`Film ${key}`));
  await first.settle();
  kept.rows.set("haus\ntitles\n1", { id: "haus\ntitles\n1", json: "{", usedAt: 1 });
  kept.rows.set("haus\ntitles\n2", { id: "haus\ntitles\n2", json: '{"name":1}', usedAt: 1 });
  const { titles, settle } = await tab();
  expect(titles.take("1")).toBeUndefined();
  expect(titles.take("2")).toBeUndefined();
  expect(titles.take("3")).toEqual(film("Film 3"));
  await settle();
  expect(kept.rows.size).toBe(1);
});

test("what was marked, or forgotten, does not come back as it was", async () => {
  const { tab, kept } = browser();
  const first = await tab();
  first.titles.put("a", film("101"));
  first.titles.put("b", film("102"));
  first.titles.put("c", film("103"));
  await first.settle();
  const { disk, titles, settle } = await tab();
  disk.of("haus").forgetTitles(["101"]);
  titles.forget((key) => key === "b");
  expect(["a", "b", "c"].map((key) => titles.take(key)?.title)).toEqual([
    undefined,
    undefined,
    "103",
  ]);
  await settle();
  expect(kept.rows.size).toBe(1);
});

test("a browser that keeps nothing, or has no room, is no trouble", async () => {
  const refused = browser();
  refused.now.fails = true;
  const { disk, titles, waiting } = await refused.tab();
  titles.put("1", film("Afterglow"));
  expect(titles.take("1")).toBeUndefined();
  expect(waiting).toHaveLength(0);
  await disk.of("haus").loaded();

  const full = browser();
  const tab = await full.tab();
  full.now.fails = true;
  tab.titles.put("1", film("Afterglow"));
  await tab.settle();
  await tab.settle();
  tab.titles.put("2", film("Solstice"));
  await tab.settle();
  const { writes } = full.now;
  tab.titles.put("3", film("Solstice"));
  await tab.settle();
  expect(full.now.writes).toBe(writes);
});

test("what the server said before the disk was read is newer", async () => {
  const { tab, kept } = browser();
  const first = await tab();
  first.titles.put("1", film("Old"));
  await first.settle();
  const second = tab();
  // Both are read at once, and the server happened to be faster.
  const { titles, settle } = await second;
  titles.put("1", film("New"));
  expect(titles.take("1")).toBeUndefined();
  await settle();
  expect(kept.rows.get("haus\ntitles\n1")?.json).toContain("New");
});

test("read before the app was there, it is on the first page without any wait", () => {
  const { store } = testPages();
  const rows = [{ id: "haus\ntitles\n1", json: '{"title":"Afterglow"}', usedAt: 1 }];
  const open = (owner: string) =>
    makePageDisk({
      owner,
      store,
      secrets: () => [],
      early: { kind: "Read", found: { owner: "anna", rows } },
    })
      .of("haus")
      .shelf("titles", S.Struct({ title: S.String }))
      .take("1");
  expect(open("anna")).toEqual(film("Afterglow"));
  expect(open("ben")).toBeUndefined();
});
