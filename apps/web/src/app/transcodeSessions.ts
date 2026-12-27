import type { TranscodeSession } from "../client/playback";
import { onPageExit } from "./pageExit";

/** Ends one session; `keepalive` when the page itself is going away. */
export type StopSession<T> = (session: T, options: { readonly keepalive: boolean }) => void;

type Session = { readonly id: string };

/**
 * The session a player is streaming, so none outlives its use: a transcode, or a tuned channel. A session is stopped
 * when it is detached (a re-plan replaced it, the player closed, the episode changed) or when the
 * page exits, and never twice.
 */
export type TranscodeSessions<T extends Session = TranscodeSession> = {
  /** The player now streams `session`. */
  readonly attach: (session: T) => void;
  /** The player no longer streams `session`; it is stopped unless re-attached at once. */
  readonly detach: (session: T) => void;
  /** The page is hiding: stop the active session with a request that outlives the page. */
  readonly exit: () => void;
  /** The page came back from the back/forward cache: true when its session must be replaced. */
  readonly restore: () => boolean;
};

export const TranscodeSessions = {
  /**
   * `defer` postpones a detach-stop so React StrictMode's development-only unmount and remount
   * of the same session does not stop the session the player is still loading. Sessions are
   * compared by ID; the media kind only picks the transcoder that stops them.
   */
  make: <T extends Session = TranscodeSession>(
    stop: StopSession<T>,
    defer: (run: () => void) => void = queueMicrotask,
  ): TranscodeSessions<T> => {
    let active: T | undefined;
    let exited: string | undefined;
    return {
      attach: (session) => {
        active = session;
      },
      detach: (session) => {
        if (active?.id === session.id) active = undefined;
        defer(() => {
          if (active?.id === session.id || exited === session.id) return;
          stop(session, { keepalive: false });
        });
      },
      exit: () => {
        if (active === undefined || exited === active.id) return;
        exited = active.id;
        stop(active, { keepalive: true });
      },
      restore: () => active !== undefined && exited === active.id,
    };
  },

  /** Wire `sessions` to page exit; `onRestore` re-plans when a restored page's session was stopped. */
  onPageExit: <T extends Session>(
    target: Parameters<typeof onPageExit>[0],
    sessions: TranscodeSessions<T>,
    onRestore: () => void,
  ) =>
    onPageExit(target, {
      flush: sessions.exit,
      resume: () => {
        if (sessions.restore()) onRestore();
      },
    }),
} as const;
