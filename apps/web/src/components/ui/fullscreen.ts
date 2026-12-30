import { useEffect, useState } from "react";

const isOn = () => document.fullscreenElement !== null;

/** Players on screen. The next episode brings its own as the one before it goes. */
let players = 0;

/**
 * Whether the page is fullscreen, and a way to put it there or bring it back. The whole page goes,
 * not the player: the next episode has another player, and dialogs open outside of it.
 */
export function useFullscreen() {
  const [on, setOn] = useState(false);
  useEffect(() => {
    const update = () => setOn(isOn());
    update();
    document.addEventListener("fullscreenchange", update);
    return () => document.removeEventListener("fullscreenchange", update);
  }, []);
  useEffect(() => {
    players += 1;
    return () => {
      players -= 1;
      // Once the player that takes over, if one does, is there.
      queueMicrotask(() => {
        // Refused only when the page has just left fullscreen by itself.
        if (players === 0 && isOn()) document.exitFullscreen().catch(() => {});
      });
    };
  }, []);

  function toggle() {
    // Headless and embedded contexts may not offer fullscreen; the button is then a no-op.
    if (!document.fullscreenEnabled) return;
    const request = isOn()
      ? document.exitFullscreen()
      : document.documentElement.requestFullscreen();
    // A refused request leaves the page as it was; resync the icon with reality.
    request.catch(() => setOn(isOn()));
  }
  return { on, toggle };
}
