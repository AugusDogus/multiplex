import type { Page, PageStore } from "./pageStore";

/** What a browser keeps, which outlives the app and is shared by its tabs. */
export function testPages() {
  const kept = { owner: undefined as string | undefined, rows: new Map<string, Page>() };
  const now = { fails: false, writes: 0, ms: 0 };
  const store: PageStore = {
    read: () =>
      now.fails
        ? Promise.reject(new Error("refused"))
        : Promise.resolve({ owner: kept.owner, rows: [...kept.rows.values()] }),
    claim: (owner) => {
      kept.owner = owner;
      kept.rows.clear();
      return Promise.resolve();
    },
    write: (owner, { puts, uses, deletes }) => {
      now.writes += 1;
      if (now.fails) return Promise.reject(new Error("full"));
      if (kept.owner !== owner) return Promise.resolve("NotOurs");
      for (const page of puts) kept.rows.set(page.id, page);
      for (const { id, usedAt } of uses) {
        const page = kept.rows.get(id);
        if (page) kept.rows.set(id, { ...page, usedAt });
      }
      for (const id of deletes) kept.rows.delete(id);
      return Promise.resolve("Written");
    },
    clear: () => Promise.resolve(),
  };
  return { kept, now, store };
}
