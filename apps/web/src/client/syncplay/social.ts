export type ChatMessage = {
  readonly id: string;
  readonly userId: number | null;
  readonly author: string;
  readonly body: string;
  readonly sentAtMs: number;
};

export type Reaction = {
  readonly id: string;
  readonly userId: number | null;
  readonly author: string;
  readonly emoji: string;
  readonly sentAtMs: number;
};

/** Ordered, id-deduplicated, bounded room message log. */
export type ChatLog = {
  readonly max: number;
  readonly messages: readonly ChatMessage[];
};

export const ChatLog = {
  empty: (max: number): ChatLog => ({ max, messages: [] }),
  /** Returns the same log when `message.id` is already present, so callers can detect replays. */
  append: (log: ChatLog, message: ChatMessage): ChatLog => {
    if (log.messages.some((m) => m.id === message.id)) return log;
    const messages = [...log.messages, message];
    return { max: log.max, messages: messages.slice(Math.max(0, messages.length - log.max)) };
  },
} as const;

/** Bounded set of reaction ids already seen, so replays never re-burst. */
export type ReactionSeen = { readonly max: number; readonly ids: readonly string[] };

export const ReactionSeen = {
  empty: (max: number): ReactionSeen => ({ max, ids: [] }),
  has: (seen: ReactionSeen, id: string) => seen.ids.includes(id),
  add: (seen: ReactionSeen, id: string): ReactionSeen => {
    const ids = [...seen.ids, id];
    return { max: seen.max, ids: ids.slice(Math.max(0, ids.length - seen.max)) };
  },
} as const;
