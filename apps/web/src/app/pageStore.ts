/**
 * Where opened pages are kept over a reload: IndexedDB, which a browser may not have, may refuse or
 * may have no room in. No failure here is more than something forgotten. Nothing is imported, so
 * that the page can start to read before the app itself has arrived.
 *
 * It holds the pages of one sign-in, whose name is written beside them. Every use of it looks at
 * that name first, so another tab that has signed out, or in as somebody else, is never mixed in.
 */

/** Raised when what is written has another form. Whatever older versions wrote is dropped then. */
const version = 1;
const name = "multiplex-pages";
const pages = "pages";
const about = "about";
const ownerKey = "owner";

export type Page = {
  /** The server, the kind of thing and its key there. */
  readonly id: string;
  readonly json: string;
  readonly usedAt: number;
};

type Changes = {
  readonly puts: readonly Page[];
  /** Pages that were looked at again, and are as they were. */
  readonly uses: readonly Pick<Page, "id" | "usedAt">[];
  readonly deletes: readonly string[];
};

/** Everything there is, as it was written. Whoever reads it checks whose and what it is. */
export type Found = { readonly owner: unknown; readonly rows: readonly unknown[] };

export type PageStore = {
  readonly read: () => Promise<Found>;
  /** Makes it `owner`'s. What anybody else left there goes. */
  readonly claim: (owner: string) => Promise<void>;
  readonly write: (owner: string, changes: Changes) => Promise<"Written" | "NotOurs">;
  readonly clear: () => Promise<void>;
};

const once = { once: true } as const;

const answer = <A>(request: IDBRequest<A>) =>
  new Promise<A>((resolve, reject) => {
    request.addEventListener("success", () => resolve(request.result), once);
    request.addEventListener("error", () => reject(request.error), once);
  });

const done = (transaction: IDBTransaction) =>
  new Promise<void>((resolve, reject) => {
    transaction.addEventListener("complete", () => resolve(), once);
    transaction.addEventListener("error", () => reject(transaction.error), once);
    transaction.addEventListener("abort", () => reject(transaction.error), once);
  });

let opening: Promise<IDBDatabase> | undefined;
/** The next use opens it again. */
function closed() {
  opening = undefined;
}

function open(): Promise<IDBDatabase> {
  opening ??= new Promise<IDBDatabase>((resolve, reject) => {
    // Without IndexedDB, or where it is refused, this throws, which rejects.
    const request = indexedDB.open(name, version);
    request.addEventListener("upgradeneeded", () => {
      const { result: db } = request;
      for (const store of Array.from(db.objectStoreNames)) db.deleteObjectStore(store);
      db.createObjectStore(pages, { keyPath: "id" });
      db.createObjectStore(about);
    });
    request.addEventListener("success", () => {
      const { result: db } = request;
      // A newer version of the app in another tab waits for this.
      db.addEventListener("versionchange", () => {
        db.close();
        closed();
      });
      db.addEventListener("close", closed);
      resolve(db);
    });
    request.addEventListener("error", () => reject(request.error));
    request.addEventListener("blocked", () =>
      reject(new Error("An older tab holds the database open.")),
    );
  });
  opening.catch(closed);
  return opening;
}

async function change<A>(
  mode: IDBTransactionMode,
  run: (rows: IDBObjectStore, notes: IDBObjectStore) => Promise<A>,
): Promise<A> {
  const transaction = (await open()).transaction([pages, about], mode);
  const finished = done(transaction);
  // Heard below. Without this a failure would count as heard by nobody meanwhile.
  finished.catch(() => {});
  const result = await run(transaction.objectStore(pages), transaction.objectStore(about));
  if (mode === "readonly") return result;
  // Does not wait for the page to be idle, which it never is again when it closes.
  transaction.commit();
  await finished;
  return result;
}

export const browserPages: PageStore = {
  read: () =>
    change("readonly", async (rows, notes) => {
      const [owner, all]: [unknown, unknown[]] = await Promise.all([
        answer<unknown>(notes.get(ownerKey)),
        answer(rows.getAll()),
      ]);
      return { owner, rows: all };
    }),

  claim: (owner) =>
    change("readwrite", async (rows, notes) => {
      if ((await answer<unknown>(notes.get(ownerKey))) === owner) return;
      rows.clear();
      notes.put(owner, ownerKey);
    }),

  write: (owner, { puts, uses, deletes }) =>
    change("readwrite", async (rows, notes) => {
      if ((await answer<unknown>(notes.get(ownerKey))) !== owner) return "NotOurs";
      for (const page of puts) rows.put(page);
      for (const id of deletes) rows.delete(id);
      await Promise.all(
        uses.map(async ({ id, usedAt }) => {
          const row = await answer<unknown>(rows.get(id));
          if (typeof row === "object" && row !== null) rows.put({ ...row, usedAt });
        }),
      );
      return "Written";
    }),

  clear: () =>
    change("readwrite", async (rows, notes) => {
      rows.clear();
      notes.clear();
      await Promise.resolve();
    }),
};

/** What was read before the app arrived, or is still being read. */
export type Early =
  | { readonly kind: "Read"; readonly found: Found }
  | { readonly kind: "Reading"; readonly found: Promise<Found> };
let early: Early | undefined;

function isSignedIn() {
  try {
    return localStorage.getItem("mpx.session") !== null;
  } catch {
    return false;
  }
}

/**
 * Starts to read while the app is still on its way, so that its first page can have it. What this
 * answers is settled once it has been read, or there is nothing to read.
 */
export function readEarly(): Promise<void> {
  if (!isSignedIn()) return Promise.resolve();
  const reading = browserPages.read();
  early = { kind: "Reading", found: reading };
  return reading.then(
    (found) => {
      if (early?.kind === "Reading" && early.found === reading) early = { kind: "Read", found };
    },
    // Whoever takes it hears why it failed.
    () => {},
  );
}

/** What was read early, once: it is old after that. */
export function takeEarly(): Early {
  const taken: Early = early ?? { kind: "Reading", found: browserPages.read() };
  early = undefined;
  return taken;
}
