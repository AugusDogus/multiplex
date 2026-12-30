import {
  type MouseEvent,
  type PointerEvent,
  type RefObject,
  useEffect,
  useRef,
  useState,
  useSyncExternalStore,
} from "react";

/** Timings and distances of the player's touch and press gestures. */
const Gesture = {
  /** A press this long is a hold. */
  holdMs: 400,
  /** Movement beyond this is a drag, not a tap or a hold. */
  slopPx: 12,
  /** A second tap this soon makes a double tap. */
  doubleTapMs: 280,
  /** Letting go past this closes the player; a quick flick needs less. */
  dismissPx: 160,
  flickPx: 40,
  flickPxPerMs: 0.6,
  settleMs: 280,
} as const;

/** Where the finger has gone, in the direction the viewer sees as down. */
export const Swipe = {
  /** The phone player lies on its side, so down on screen is left on the device. */
  down: (dx: number, dy: number, sideways: boolean) => (sideways ? -dx : dy),
  closes: (downPx: number, elapsedMs: number) =>
    downPx >= Gesture.dismissPx ||
    (downPx >= Gesture.flickPx && downPx / Math.max(1, elapsedMs) >= Gesture.flickPxPerMs),
} as const;

function useMedia(query: string) {
  return useSyncExternalStore(
    (listener) => {
      const list = window.matchMedia(query);
      list.addEventListener("change", listener);
      return () => list.removeEventListener("change", listener);
    },
    () => window.matchMedia(query).matches,
    () => false,
  );
}

/**
 * How the player is laid out: on phones the controls sit over the picture, and one held upright
 * shows the video sideways so it fills the screen.
 */
export function usePhoneLayout() {
  const phone = useMedia(
    "(pointer: coarse) and (max-width: 767px), (pointer: coarse) and (max-height: 500px)",
  );
  const upright = useMedia("(orientation: portrait)");
  return { phone, sideways: phone && upright };
}

type Press = {
  readonly id: number;
  readonly x: number;
  readonly y: number;
  readonly at: number;
  readonly touch: boolean;
  phase: "Pressed" | "Held" | "Dragging" | "Ignored";
};

type SurfaceOptions = {
  /** The element a swipe down moves with the finger. */
  readonly frame: RefObject<HTMLElement | null>;
  readonly sideways: boolean;
  readonly swipeCloses: boolean;
  /** Whether a hold may change the speed (never in Watch Together). */
  readonly holds: boolean;
  readonly onHold: (holding: boolean) => void;
  readonly onClick: () => void;
  readonly onDoubleClick: () => void;
  readonly onTap: () => void;
  readonly onDoubleTap: (side: "Back" | "Forward") => void;
  readonly onDismiss: () => void;
};

/**
 * Presses on the picture. Mouse: click and double click. Touch: tap, double tap on either half,
 * swipe down to close. Both: press and hold.
 */
export function usePlayerSurface(options: SurfaceOptions) {
  const latest = useRef(options);
  latest.current = options;
  const press = useRef<Press | undefined>(undefined);
  const holdTimer = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  const tap = useRef<{ readonly at: number; readonly side: "Back" | "Forward" } | undefined>(
    undefined,
  );
  const leaveTimer = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  /** The browser clicks after every press; a hold, a drag or a tap has already been handled. */
  const swallowClick = useRef(false);
  const lastTouch = useRef(false);
  const [holding, setHolding] = useState(false);

  useEffect(
    () => () => {
      clearTimeout(holdTimer.current);
      clearTimeout(leaveTimer.current);
    },
    [],
  );

  function move(downPx: number, settle: boolean) {
    const frame = latest.current.frame.current;
    if (frame === null) return;
    frame.style.transition = settle ? `transform ${Gesture.settleMs}ms ease-out` : "none";
    frame.style.transform = downPx === 0 ? "" : `translate3d(0, ${downPx}px, 0)`;
  }

  /** Lets the player slide out where the finger was taking it, and closes it then. */
  function leave() {
    const frame = latest.current.frame.current;
    if (frame === null || window.matchMedia("(prefers-reduced-motion: reduce)").matches)
      return latest.current.onDismiss();
    move(frame.offsetHeight, true);
    frame.style.transition += `, opacity ${Gesture.settleMs}ms ease-out`;
    frame.style.opacity = "0";
    frame.style.pointerEvents = "none";
    leaveTimer.current = setTimeout(() => latest.current.onDismiss(), Gesture.settleMs);
  }

  function hold(next: boolean) {
    setHolding(next);
    latest.current.onHold(next);
  }

  function tapped(side: "Back" | "Forward", at: number) {
    const last = tap.current;
    tap.current = { at, side };
    if (last?.side === side && at - last.at <= Gesture.doubleTapMs)
      return latest.current.onDoubleTap(side);
    // At once. A second tap takes back what the first one did.
    latest.current.onTap();
  }

  function end(event: PointerEvent<HTMLElement>, cancelled: boolean) {
    const now = press.current;
    if (now === undefined || now.id !== event.pointerId) return;
    press.current = undefined;
    clearTimeout(holdTimer.current);
    if (now.phase !== "Pressed" || now.touch) swallowClick.current = true;
    if (now.phase === "Held") return hold(false);
    const { sideways } = latest.current;
    if (now.phase === "Dragging") {
      const down = Swipe.down(event.clientX - now.x, event.clientY - now.y, sideways);
      if (!cancelled && Swipe.closes(down, event.timeStamp - now.at)) return leave();
      return move(0, true);
    }
    if (!now.touch || cancelled || now.phase === "Ignored") return;
    const rect = event.currentTarget.getBoundingClientRect();
    const along = sideways
      ? (event.clientY - rect.top) / rect.height
      : (event.clientX - rect.left) / rect.width;
    tapped(along < 0.5 ? "Back" : "Forward", event.timeStamp);
  }

  return {
    holding,
    handlers: {
      onPointerDown: (event: PointerEvent<HTMLElement>) => {
        if (press.current !== undefined || event.button !== 0) return;
        swallowClick.current = false;
        const now: Press = {
          id: event.pointerId,
          x: event.clientX,
          y: event.clientY,
          at: event.timeStamp,
          touch: event.pointerType !== "mouse",
          phase: "Pressed",
        };
        press.current = now;
        lastTouch.current = now.touch;
        event.currentTarget.setPointerCapture(event.pointerId);
        if (!latest.current.holds) return;
        holdTimer.current = setTimeout(() => {
          if (press.current !== now || now.phase !== "Pressed") return;
          now.phase = "Held";
          hold(true);
        }, Gesture.holdMs);
      },
      onPointerMove: (event: PointerEvent<HTMLElement>) => {
        const now = press.current;
        if (now === undefined || now.id !== event.pointerId || now.phase === "Held") return;
        const dx = event.clientX - now.x;
        const dy = event.clientY - now.y;
        const { sideways, swipeCloses } = latest.current;
        const down = Swipe.down(dx, dy, sideways);
        if (now.phase === "Pressed" && Math.hypot(dx, dy) >= Gesture.slopPx) {
          clearTimeout(holdTimer.current);
          now.phase =
            now.touch && swipeCloses && down >= Gesture.slopPx * 0.7 ? "Dragging" : "Ignored";
        }
        if (now.phase === "Dragging") move(Math.max(0, down), false);
      },
      onPointerUp: (event: PointerEvent<HTMLElement>) => end(event, false),
      onPointerCancel: (event: PointerEvent<HTMLElement>) => end(event, true),
      onClick: () => {
        if (swallowClick.current) swallowClick.current = false;
        else latest.current.onClick();
      },
      onDoubleClick: () => {
        // A double tap also reports a double click, and has already skipped.
        if (!lastTouch.current) latest.current.onDoubleClick();
      },
      // A long press would otherwise open the browser's video menu.
      onContextMenu: (event: MouseEvent<HTMLElement>) => event.preventDefault(),
    },
  };
}
