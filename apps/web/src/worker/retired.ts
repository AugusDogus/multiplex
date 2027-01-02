/**
 * What `serve.ts` answers in place of `sw.js` when the site runs with `SITE_WORKER=off`. Browsers ask
 * for that file again by themselves, past the worker they have. This one takes its place at once,
 * throws away the files it kept, and ends itself, so that every request goes to the server again.
 */
export const retiredWorker = `self.addEventListener("install", () => self.skipWaiting());
self.addEventListener("activate", (event) => event.waitUntil((async () => {
  for (const name of await caches.keys()) if (name.startsWith("multiplex-site-")) await caches.delete(name);
  await self.registration.unregister();
})()));
`;
