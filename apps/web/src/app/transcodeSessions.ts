import { onPageExit } from "./pageExit";

/** Ends one PMS transcode session; `keepalive` when the page itself is going away. */
export type StopTranscode = (sessionId: string, options: { readonly keepalive: boolean }) => void;

/**
 * The transcode session a player is streaming, so none outlives its use. A session is stopped
 * when it is detached (a re-plan replaced it, the player closed, the episode changed) or when the
 * page exits, and never twice.
 */
export type TranscodeSessions = {
  /** The player now streams `session`. */
  readonly attach: (session: string) => void;
  /** The player no longer streams `session`; it is stopped unless re-attached at once. */
  readonly detach: (session: string) => void;
  /** The page is hiding: stop the active session with a request that outlives the page. */
  readonly exit: () => void;
  /** The page came back from the back/forward cache: true when its session must be replaced. */
  readonly restore: () => boolean;
};

export const TranscodeSessions = {
  /**
   * `defer` postpones a detach-stop so React StrictMode's development-only unmount and remount
   * of the same session does not stop the session the player is still loading.
   */
  make: (
    stop: StopTranscode,
    defer: (run: () => void) => void = queueMicrotask,
  ): TranscodeSessions => {
    let active: string | undefined;
    let exited: string | undefined;
    return {
      attach: (session) => {
        active = session;
      },
      detach: (session) => {
        if (active === session) active = undefined;
        defer(() => {
          if (active === session || exited === session) return;
          stop(session, { keepalive: false });
        });
      },
      exit: () => {
        if (active === undefined || exited === active) return;
        exited = active;
        stop(active, { keepalive: true });
      },
      restore: () => active !== undefined && exited === active,
    };
  },

  /** Wire `sessions` to page exit; `onRestore` re-plans when a restored page's session was stopped. */
  onPageExit: (
    target: Parameters<typeof onPageExit>[0],
    sessions: TranscodeSessions,
    onRestore: () => void,
  ) =>
    onPageExit(target, {
      flush: sessions.exit,
      resume: () => {
        if (sessions.restore()) onRestore();
      },
    }),
} as const;
