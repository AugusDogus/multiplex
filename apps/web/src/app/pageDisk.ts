/** Opened pages as they are kept over a reload, for the one account that is signed in. */
import { Result, Schema as S } from "effect";
import type { Endpoints } from "../client/config";
import { browserPages, type Early, type Found, type PageStore, takeEarly } from "./pageStore";
import { SessionFingerprint } from "./storage";

/** What one kind of page has on disk, by the keys that the page cache uses. */
export type DiskShelf<A> = {
  /** What was there when the app opened, handed over once: from then on the memory has it. */
  readonly take: (key: string) => A | undefined;
  readonly put: (key: string, value: A) => void;
  /** It is looked at, so it is not the longest unused any more. */
  readonly use: (key: string) => void;
  readonly forget: (match: (key: string) => boolean) => void;
  /** Hears when what was there has been read, which can be after the first page was drawn. */
  readonly onLoaded: (listener: () => void) => void;
};

/** What one server has there. */
export type ServerDisk = {
  readonly shelf: <A>(kind: string, shape: S.Codec<A, unknown>) => DiskShelf<A>;
  /** Drops what was not looked at yet and has one of these titles in it, or something of them. */
  readonly forgetTitles: (ratingKeys: readonly string[]) => void;
  /** Settled as soon as what was there is known, or it has taken too long to wait for. */
  readonly loaded: () => Promise<void>;
};

const Row = S.Struct({ id: S.String, json: S.String, usedAt: S.Finite });
const decodeRow = S.decodeUnknownResult(Row);

/**
 * In characters: some 80 pages of a library. All of it is read as the app starts, and twice as much
 * takes too long for the first frame. The longest unused go first.
 */
const limitOf = 4_000_000;
/** Changes wait this long for others to be written with. */
const batchMs = 1_000;
/** Nobody waits longer than this for what the browser kept. */
const patienceMs = 300;

/** Whose pages they are: the sign-in, without its token, and where it is good. */
export const pagesOwner = (endpoints: Endpoints, token: string) =>
  `${endpoints.kind === "Live" ? "Live" : endpoints.origin} ${SessionFingerprint.of(token)}`;

const inTheBackground = (run: () => void) => {
  const timer = setTimeout(() => {
    if (typeof requestIdleCallback === "function") requestIdleCallback(run, { timeout: batchMs });
    else run();
  }, batchMs);
  return () => clearTimeout(timer);
};

export function makePageDisk(options: {
  readonly owner: string;
  /** Tokens. Anything that has one in it is not written. */
  readonly secrets: () => readonly string[];
  readonly store?: PageStore;
  readonly early?: Early;
  readonly limit?: number;
  readonly now?: () => number;
  /** Runs what it is given after a while. The answer cancels that. */
  readonly later?: (run: () => void) => () => void;
}) {
  const { owner, secrets, store = browserPages, now = Date.now } = options;
  const { later = inTheBackground } = options;
  let limit = options.limit ?? limitOf;
  /** Written before the app opened, and not looked at yet. */
  const old = new Map<string, string>();
  /** Everything there is on disk, as far as this tab knows. */
  const written = new Map<string, { readonly size: number; readonly usedAt: number }>();
  const puts = new Map<string, unknown>();
  const uses = new Set<string>();
  const deletes = new Set<string>();
  const listeners = new Set<() => void>();
  let state: "Loading" | "On" | "Off" = "Loading";
  let cancel: (() => void) | undefined;
  let failures = 0;

  /** Nothing can be kept in this browser. Everything is read from the server, as ever. */
  function off() {
    state = "Off";
  }

  function accept(found: Found): Promise<void> {
    if (isOff()) return Promise.resolve();
    if (found.owner !== owner) return store.claim(owner).then(begin).catch(off);
    for (const raw of found.rows) {
      const row = decodeRow(raw);
      if (Result.isFailure(row)) continue;
      const { id, json, usedAt } = row.success;
      written.set(id, { size: json.length, usedAt });
      // Read again from the server already, which is newer.
      if (!puts.has(id) && !deletes.has(id)) old.set(id, json);
    }
    begin();
    return Promise.resolve();
  }

  function begin() {
    if (isOff()) return;
    state = "On";
    for (const listener of listeners) listener();
    listeners.clear();
    if (puts.size + uses.size + deletes.size > 0 || isTooMuch()) schedule();
  }

  /** It can be closed while something is awaited. */
  const isOff = () => state === "Off";
  const sizeOf = () => [...written.values()].reduce((sum, { size }) => sum + size, 0);
  const isTooMuch = () => sizeOf() > limit;

  function schedule() {
    if (state === "On") cancel ??= later(() => void flush());
  }

  function drop(id: string) {
    old.delete(id);
    puts.delete(id);
    uses.delete(id);
    // Until it is loaded, it is not known what is there.
    if (state !== "Loading" && !written.has(id)) return;
    deletes.add(id);
    schedule();
  }

  /** What goes to the disk now, with the longest unused taken out if that is too much. */
  function batch() {
    const usedAt = now();
    const known = secrets().filter((secret) => secret !== "");
    const isSafe = (text: string) =>
      !/x-plex-token/i.test(text) && !known.some((secret) => text.includes(secret));
    const fresh = [...puts].flatMap(([id, value]) => {
      const json = JSON.stringify(value);
      if (json.length <= limit / 4 && isSafe(json) && isSafe(id)) return [{ id, json, usedAt }];
      deletes.add(id);
      return [];
    });
    for (const id of deletes) written.delete(id);
    for (const { id, json } of fresh) written.set(id, { size: json.length, usedAt });
    const seen = [...uses].flatMap((id) => {
      const page = written.get(id);
      if (page === undefined || puts.has(id)) return [];
      written.set(id, { ...page, usedAt });
      return [{ id, usedAt }];
    });
    let size = sizeOf();
    if (size > limit)
      for (const [id, page] of [...written].toSorted(([, a], [, b]) => a.usedAt - b.usedAt)) {
        if (size <= limit * 0.9) break;
        size -= page.size;
        written.delete(id);
        deletes.add(id);
      }
    const changes = {
      puts: fresh.filter(({ id }) => written.has(id)),
      uses: seen.filter(({ id }) => written.has(id)),
      deletes: [...deletes],
    };
    puts.clear();
    uses.clear();
    deletes.clear();
    return changes;
  }

  async function flush() {
    cancel?.();
    cancel = undefined;
    if (state !== "On") return;
    const changes = batch();
    if (changes.puts.length + changes.uses.length + changes.deletes.length === 0) return;
    try {
      // Another tab has signed out, or in as somebody else: this one's pages are nobody's now.
      if ((await store.write(owner, changes)) === "NotOurs") return close();
      failures = 0;
    } catch {
      failures += 1;
      if (failures > 1) return close();
      // Most likely it is full. What did not get there is forgotten, and less is kept from now on.
      for (const { id } of changes.puts) written.delete(id);
      limit = sizeOf() / 2;
      schedule();
    }
  }

  const flushNow = () => void flush();
  const onHidden = () => {
    if (document.visibilityState === "hidden") flushNow();
  };
  if (typeof window !== "undefined") {
    window.addEventListener("pagehide", flushNow);
    document.addEventListener("visibilitychange", onHidden);
  }

  function close() {
    state = "Off";
    cancel?.();
    for (const all of [old, written, puts, uses, deletes, listeners]) all.clear();
    if (typeof window === "undefined") return;
    window.removeEventListener("pagehide", flushNow);
    document.removeEventListener("visibilitychange", onHidden);
  }

  const { early = { kind: "Reading", found: store.read() } } = options;
  // Read before the app was there, it is on the very first page.
  const loading = early.kind === "Read" ? accept(early.found) : early.found.then(accept).catch(off);

  const known = () => new Set([...old.keys(), ...written.keys(), ...puts.keys()]);

  return {
    owner,
    of: (machineIdentifier: string): ServerDisk => ({
      shelf: <A>(kind: string, shape: S.Codec<A, unknown>): DiskShelf<A> => {
        const place = `${machineIdentifier}\n${kind}\n`;
        const decode = S.decodeUnknownResult(S.fromJsonString(shape));
        return {
          take: (key) => {
            const json = old.get(place + key);
            if (json === undefined) return undefined;
            old.delete(place + key);
            const value = decode(json);
            if (Result.isSuccess(value)) return value.success;
            drop(place + key);
            return undefined;
          },
          put: (key, value) => {
            if (state === "Off") return;
            old.delete(place + key);
            deletes.delete(place + key);
            puts.set(place + key, value);
            schedule();
          },
          use: (key) => {
            if (state === "Off") return;
            uses.add(place + key);
            schedule();
          },
          forget: (match) => {
            for (const id of known())
              if (id.startsWith(place) && match(id.slice(place.length))) drop(id);
          },
          onLoaded: (listener) => {
            if (state === "Loading") listeners.add(listener);
          },
        };
      },
      forgetTitles: (ratingKeys) => {
        const names = ratingKeys.map((ratingKey) => JSON.stringify(ratingKey));
        for (const [id, json] of old)
          if (
            id.startsWith(`${machineIdentifier}\n`) &&
            names.some((title) => json.includes(title))
          )
            drop(id);
      },
      loaded: () =>
        state === "Loading"
          ? Promise.race([loading, new Promise<void>((done) => setTimeout(done, patienceMs))])
          : Promise.resolve(),
    }),
    flush,
    close,
  };
}

export type PageDisk = ReturnType<typeof makePageDisk>;

let current: PageDisk | undefined;

export const PageDisk = {
  /** The pages of `owner`. Those of anybody else are gone from then on. */
  open: (owner: string, secrets: () => readonly string[]): PageDisk => {
    if (current?.owner === owner) return current;
    current?.close();
    current = makePageDisk({ owner, secrets, early: takeEarly() });
    return current;
  },
  /** Signed out: nothing stays. */
  wipe: () => {
    current?.close();
    current = undefined;
    // Whatever cannot be removed now is never shown to anybody else, who then removes it.
    browserPages.clear().catch(() => {});
  },
} as const;
