/** A stream dropped again within this long of being reopened is not coming back. */
const intervalMs = 30_000;

/**
 * Whether a stream the server dropped is opened again. PMS ends a transcode that sat paused for a
 * few minutes and answers its segments with 404.
 */
export type StreamRecovery = { readonly reopens: () => boolean };

export const StreamRecovery = {
  make: (now: () => number = () => performance.now()): StreamRecovery => {
    let reopenedAt: number | undefined;
    return {
      reopens: () => {
        const at = now();
        if (reopenedAt !== undefined && at - reopenedAt < intervalMs) return false;
        reopenedAt = at;
        return true;
      },
    };
  },
} as const;
