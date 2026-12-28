/** When the controls over a video show: while the viewer does something, or tabs through them. */
import { type FocusEvent, useEffect, useRef, useState } from "react";

/** How long they stay while playing. */
const idleMs = 3000;

export function usePlayerChrome() {
  /** Recent pointer or key activity; lapses after `idleMs`. */
  const [awake, setAwake] = useState(true);
  /** Keyboard focus is inside the chrome, so it must stay on screen. */
  const [focused, setFocused] = useState(false);
  const idle = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  useEffect(() => {
    idle.current = setTimeout(() => setAwake(false), idleMs);
    return () => clearTimeout(idle.current);
  }, []);

  return {
    isInUse: awake || focused,
    wake: () => {
      setAwake(true);
      clearTimeout(idle.current);
      idle.current = setTimeout(() => setAwake(false), idleMs);
    },
    hide: () => setAwake(false),
    /** For every part of the chrome that can hold focus. */
    focusEvents: {
      onFocus: (event: FocusEvent<HTMLElement>) =>
        setFocused(event.target.matches(":focus-visible")),
      onBlur: (event: FocusEvent<HTMLElement>) => {
        if (!event.currentTarget.contains(event.relatedTarget)) setFocused(false);
      },
    },
  };
}
