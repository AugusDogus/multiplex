/** Following a Watch Together room: its commands move the player. */
import { type RefObject, useEffect, useState } from "react";
import { Follower, type SyncCommand } from "../../client/syncplay/follower";

export type { SyncCommand };

/** Carries out each new command. Its follower has to hear when the player seeks and when it can play. */
export function useFollower(
  media: RefObject<HTMLMediaElement | null>,
  command: SyncCommand | undefined,
  /** The command started playback, or the browser refused to. */
  onPlayed: (isBlocked: boolean) => void,
) {
  const [follower] = useState(() => Follower.make(() => media.current, onPlayed));
  useEffect(() => follower.stop, [follower]);
  useEffect(() => follower.apply(command), [follower, command]);
  return follower;
}
