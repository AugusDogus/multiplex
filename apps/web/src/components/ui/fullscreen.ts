import { type RefObject, useEffect, useState } from "react";

const isOn = () => document.fullscreenElement !== null;

/** Whether the page is fullscreen, and a way to put `element` there or bring it back. */
export function useFullscreen(element: RefObject<HTMLElement | null>) {
  const [on, setOn] = useState(false);
  useEffect(() => {
    const update = () => setOn(isOn());
    document.addEventListener("fullscreenchange", update);
    return () => document.removeEventListener("fullscreenchange", update);
  }, []);

  function toggle() {
    const el = element.current;
    // Headless and embedded contexts may not offer fullscreen; the button is then a no-op.
    if (!el || !document.fullscreenEnabled) return;
    const request = isOn() ? document.exitFullscreen() : el.requestFullscreen();
    // A refused request leaves the page as it was; resync the icon with reality.
    request.catch(() => setOn(isOn()));
  }
  return { on, toggle };
}
