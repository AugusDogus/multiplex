import { type Site, siteWorker } from "./siteWorker";

/** TypeScript's page library has no worker scope. This is as much of it as is used here. */
type Lasting = Event & { readonly waitUntil: (work: Promise<unknown>) => void };
type Fetching = Lasting & {
  readonly request: Request;
  readonly respondWith: (answer: Promise<Response>) => void;
};
declare const self: {
  readonly location: Location;
  readonly skipWaiting: () => Promise<void>;
  addEventListener(name: "install" | "activate", listen: (event: Lasting) => void): void;
  addEventListener(name: "fetch", listen: (event: Fetching) => void): void;
};
/** `precompress.ts` puts the build in its place. */
declare const SITE: Site;

const worker = siteWorker({
  site: SITE,
  origin: self.location.origin,
  stores: caches,
  fetch: (address, init) => fetch(address, init),
});

// It never waits for the last tab to close: a worker that is wrong must not outlive its successor.
self.addEventListener("install", (event) =>
  event.waitUntil(worker.install().then(() => self.skipWaiting())),
);
self.addEventListener("activate", (event) => event.waitUntil(worker.activate()));
self.addEventListener("fetch", (event) => {
  // Without navigation preload: when that fails, Firefox shows its error page whatever is answered.
  const answer = worker.answer(event.request, () => fetch(event.request));
  if (answer !== undefined) event.respondWith(answer);
});
