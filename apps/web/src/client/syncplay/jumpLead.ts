import type { ArbiterAction, ArbiterStep } from "./arbiter";

const maxLeadMs = 5_000;

/**
 * Aims the jumps that keep a player with a playing room. The room does not wait while a player gets
 * going again, so one that needs longer than the room's hard limit would land behind every time and
 * be sent on for good. Once a second jump in a row has missed, the next aim ahead by what it lost.
 */
export type JumpLead = {
  /** The room's command, and the jumps made under it since the player was last near enough. */
  readonly commandId: number;
  readonly jumps: number;
  /** Forgotten with them: a jump to what is buffered takes no time, the next may take seconds. */
  readonly leadMs: number;
};

export const JumpLead = {
  none: { commandId: -1, jumps: 0, leadMs: 0 } satisfies JumpLead,

  /** What to do about `step`, with a jump aimed ahead. `playerMs` is unset while the player loads or stands still. */
  aim: (
    before: JumpLead,
    { accepted, action, state }: ArbiterStep,
    playerMs: number | undefined,
  ): { readonly lead: JumpLead; readonly action: ArbiterAction } => {
    if (!accepted) return { lead: before, action };
    const { commandId, positionMs, paused } = state;
    const jumps = action.kind === "hard_seek" && !paused;
    if (paused || commandId !== before.commandId || (playerMs !== undefined && !jumps))
      return { lead: { commandId, jumps: jumps ? 1 : 0, leadMs: 0 }, action };
    if (!jumps) return { lead: before, action };
    // The first jump may have had to fetch the video, which the next need not. How that one lands
    // says how quick the player itself is.
    const lostMs = playerMs !== undefined && before.jumps >= 2 ? positionMs - playerMs : 0;
    const leadMs = Math.min(maxLeadMs, Math.max(0, before.leadMs + lostMs));
    return {
      lead: { commandId, jumps: before.jumps + 1, leadMs },
      action: { ...action, positionMs: action.positionMs + leadMs },
    };
  },
} as const;
