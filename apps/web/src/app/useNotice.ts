import { useCallback, useMemo, useRef, useState } from "react";
import type { Problem } from "../client/problem";

/** What a notice is about, so that it goes when that works again. */
type Topic =
  | "Address"
  | "Open"
  | "Play"
  | "Room"
  | "Watchlist"
  | "ContinueWatching"
  | "Refresh"
  | "Server"
  | "Pins"
  | "Watched"
  | "Playlist"
  | "Progress"
  | "Stream"
  | "UpNext";

type Notice = { readonly topic: Topic; readonly problem: Problem };

/**
 * One notice at a time. It stays until the viewer dismisses it, something newer goes wrong, or what
 * it is about works again (`settle`). What went well is said beside it, for a moment.
 */
export function useNotice(initial: Notice | null = null) {
  const [notice, setNotice] = useState(initial);
  /** A new object each time, so that the same words said again stay up as long. */
  const [done, setDone] = useState<{ readonly text: string } | null>(null);
  const shown = useRef(notice);
  shown.current = notice;
  /** Dismissed, and not worked since: `remind` leaves these alone. */
  const dismissed = useRef(new Set<Topic>());

  const say = useCallback((topic: Topic, problem: Problem) => {
    setNotice({ topic, problem });
    setDone(null);
  }, []);
  const remind = useCallback(
    (topic: Topic, problem: Problem) => {
      if (!dismissed.current.has(topic)) say(topic, problem);
    },
    [say],
  );
  const settle = useCallback((topic: Topic) => {
    dismissed.current.delete(topic);
    setNotice((now) => (now?.topic === topic ? null : now));
  }, []);
  const tell = useCallback(
    (topic: Topic, text: string) => {
      settle(topic);
      setDone({ text });
    },
    [settle],
  );
  const forget = useCallback(() => setDone(null), []);
  const dismiss = useCallback(() => {
    if (shown.current !== null) dismissed.current.add(shown.current.topic);
    setNotice(null);
  }, []);
  const clear = useCallback(() => {
    dismissed.current.clear();
    setNotice(null);
    setDone(null);
  }, []);

  return useMemo(
    () => ({
      problem: notice?.problem ?? null,
      topic: notice?.topic ?? null,
      /** Something the viewer did went wrong. */
      say,
      /** Something in the background keeps going wrong: silent once dismissed, until it works. */
      remind,
      settle,
      /** What the viewer just did, once it is done and nothing else on the page shows it. */
      done,
      tell,
      /** The viewer has had time to read `done`. */
      forget,
      dismiss,
      clear,
    }),
    [notice, done, say, remind, settle, tell, forget, dismiss, clear],
  );
}

export type Notices = ReturnType<typeof useNotice>;
