/**
 * Page teardown hooks for playback reporting. `pagehide` fires on tab close, reload and
 * navigation in every modern browser (unlike `unload`), and listening to it keeps the page
 * eligible for the back/forward cache (unlike `beforeunload`). `flush` runs once per hide;
 * `resume` runs when a hidden page is restored from that cache and playback may continue.
 */
export function onPageExit(
  target: Pick<EventTarget, "addEventListener" | "removeEventListener">,
  handlers: { readonly flush: () => void; readonly resume: () => void },
): () => void {
  const hide = () => handlers.flush();
  const show = (event: Event) => {
    if (Reflect.get(event, "persisted") === true) handlers.resume();
  };
  target.addEventListener("pagehide", hide);
  target.addEventListener("pageshow", show);
  return () => {
    target.removeEventListener("pagehide", hide);
    target.removeEventListener("pageshow", show);
  };
}
