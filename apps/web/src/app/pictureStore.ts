/**
 * Pictures that were shown, kept in this browser so that the next start has them at once. Like
 * `pageStore`, it may not be there, and no failure here is more than a picture asked for again.
 * Nothing is imported, so that the page can read the first ones before the app itself has arrived.
 *
 * A picture is kept under its server and its path there, without a token or an address.
 */
const version = 1;
const name = "multiplex-pictures";
const pictures = "pictures";
const byUse = "usedAt";
/** Which pictures a page showed last, by its address. */
const pages = "pages";

/** Some forty rows of posters and the pages opened from them. The longest unused go first. */
const limit = 1_500;
/** Looked at again this soon, a picture is not written again only to say so. */
const sameUseMs = 24 * 60 * 60 * 1_000;
/** What one page shows at its top, on any window. */
const mostOfPage = 60;

type Kept = { readonly key: string; readonly picture: Blob; readonly usedAt: number };
const isKept = (row: unknown): row is Kept =>
  typeof row === "object" &&
  row !== null &&
  "key" in row &&
  typeof row.key === "string" &&
  "picture" in row &&
  row.picture instanceof Blob &&
  "usedAt" in row &&
  typeof row.usedAt === "number";

const once = { once: true } as const;
const answer = <A>(request: IDBRequest<A>) =>
  new Promise<A>((resolve, reject) => {
    request.addEventListener("success", () => resolve(request.result), once);
    request.addEventListener("error", () => reject(request.error), once);
  });

let opening: Promise<IDBDatabase> | undefined;
const closed = () => {
  opening = undefined;
};
function open(): Promise<IDBDatabase> {
  opening ??= new Promise<IDBDatabase>((resolve, reject) => {
    // Without IndexedDB, or where it is refused, this throws, which rejects.
    const request = indexedDB.open(name, version);
    request.addEventListener("upgradeneeded", () => {
      const { result: db } = request;
      for (const store of Array.from(db.objectStoreNames)) db.deleteObjectStore(store);
      db.createObjectStore(pictures, { keyPath: "key" }).createIndex(byUse, byUse);
      db.createObjectStore(pages);
    });
    request.addEventListener("success", () => {
      const { result: db } = request;
      db.addEventListener("versionchange", () => {
        db.close();
        closed();
      });
      db.addEventListener("close", closed);
      resolve(db);
    });
    request.addEventListener("error", () => reject(request.error));
    request.addEventListener("blocked", () => reject(new Error("An older tab holds it open.")));
  });
  opening.catch(closed);
  return opening;
}
const stores = async (mode: IDBTransactionMode) => {
  const transaction = (await open()).transaction([pictures, pages], mode);
  return { pictures: transaction.objectStore(pictures), pages: transaction.objectStore(pages) };
};

function isSignedIn() {
  try {
    return localStorage.getItem("mpx.session") !== null;
  } catch {
    return false;
  }
}

let added = 0;
async function trim() {
  const rows = (await stores("readwrite")).pictures;
  const over = (await answer(rows.count())) - limit;
  if (over <= 0) return;
  let left = over;
  const cursor = rows.index(byUse).openCursor();
  cursor.addEventListener("success", () => {
    if (cursor.result === null || left === 0) return;
    left -= 1;
    cursor.result.delete();
    cursor.result.continue();
  });
}

export const PictureStore = {
  /** The picture under `key`, if it was kept. */
  get: async (key: string): Promise<Blob | undefined> => {
    try {
      const row = await answer<unknown>((await stores("readonly")).pictures.get(key));
      if (!isKept(row)) return undefined;
      if (Date.now() - row.usedAt > sameUseMs) void PictureStore.put(key, row.picture);
      return row.picture;
    } catch {
      return undefined;
    }
  },

  put: async (key: string, picture: Blob): Promise<void> => {
    // Another tab has signed out: what this one still loads is nobody's.
    if (!isSignedIn()) return;
    try {
      const row: Kept = { key, picture, usedAt: Date.now() };
      await answer((await stores("readwrite")).pictures.put(row));
      added += 1;
      if (added % 50 === 0) await trim();
    } catch {
      // It is asked for again next time.
    }
  },

  /** Notes what the page at `address` shows, to have it ready when that opens next. */
  note: async (address: string, keys: readonly string[]): Promise<void> => {
    if (!isSignedIn()) return;
    try {
      await answer((await stores("readwrite")).pages.put(keys.slice(0, mostOfPage), address));
    } catch {
      // That page then fills in a moment later.
    }
  },

  /** Signed out: nothing stays. */
  clear: async (): Promise<void> => {
    early = new Map();
    try {
      const all = await stores("readwrite");
      all.pictures.clear();
      all.pages.clear();
    } catch {
      // There is nothing then.
    }
  },
} as const;

export type EarlyPicture = { readonly url: string; readonly bytes: number };
let early = new Map<string, EarlyPicture>();

/** Has the browser load and decode it, which it does after the first frame otherwise. */
async function prepared(picture: Blob): Promise<EarlyPicture> {
  const url = URL.createObjectURL(picture);
  const image = new Image();
  image.src = url;
  // One that cannot be drawn is the page's to deal with, as any other.
  await image.decode().catch(() => {});
  ready.push(image);
  return { url, bytes: picture.size };
}
/** Held until the page has drawn them, or the browser would let go of what it has just decoded. */
const ready: HTMLImageElement[] = [];
const heldMs = 5_000;

/** Reads what the page that opens now showed last time, while the app is still on its way. */
export async function readEarlyPictures(): Promise<void> {
  if (!isSignedIn()) return;
  try {
    const all = await stores("readonly");
    const noted = await answer<unknown>(
      all.pages.get(`${window.location.pathname}${window.location.search}`),
    );
    if (!Array.isArray(noted)) return;
    const rows = await Promise.all(
      noted.map((key: unknown) =>
        typeof key === "string" ? answer<unknown>(all.pictures.get(key)) : undefined,
      ),
    );
    early = new Map(
      await Promise.all(
        rows
          .filter(isKept)
          .map(async ({ key, picture }) => [key, await prepared(picture)] as const),
      ),
    );
    setTimeout(() => ready.splice(0), heldMs);
  } catch {
    // Every picture is then looked up when it is drawn.
  }
}

/** A picture that was read early, once: whoever takes it lets go of its address too. */
export function takeEarlyPicture(key: string): EarlyPicture | undefined {
  const picture = early.get(key);
  early.delete(key);
  return picture;
}
