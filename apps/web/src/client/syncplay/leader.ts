/** Capability projection of a room participant, used to pick who creates the next room. */
export type LeaderCandidate = {
  readonly plexUserId: number;
  readonly deviceId: string;
  readonly canCreateRoom: boolean;
  readonly isPresent: boolean;
};

export const LeaderElection = {
  /** Present participants: room creators first, then `plexUserId` ascending, then `deviceId`. */
  order: (candidates: readonly LeaderCandidate[]): readonly LeaderCandidate[] =>
    candidates
      .filter((c) => c.isPresent)
      .toSorted(
        (a, b) =>
          Number(b.canCreateRoom) - Number(a.canCreateRoom) ||
          a.plexUserId - b.plexUserId ||
          (a.deviceId < b.deviceId ? -1 : a.deviceId > b.deviceId ? 1 : 0),
      ),
} as const;
