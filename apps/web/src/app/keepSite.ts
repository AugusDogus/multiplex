/** Has the browser keep this site's own files, to open it without a network. See `siteWorker`. */
export function keepSite() {
  // A dev server has other files every time.
  if (!import.meta.env.PROD || !("serviceWorker" in navigator)) return;
  navigator.serviceWorker
    .register("/sw.js", { updateViaCache: "none" })
    // The browser looks for a newer one in its own time, which can be a day.
    .then((registration) => registration.active && registration.update())
    // It is kept another time. Everything works without it.
    .catch(() => {});
}
