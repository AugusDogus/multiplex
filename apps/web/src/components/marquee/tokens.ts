import { Schema as S } from "effect";
import raw from "../../../../../spec/tokens/marquee.tokens.json";

/**
 * The few Marquee values that drive behaviour rather than styling (counts and bounds),
 * read from the DTCG source so JS never duplicates a token. Styling stays in marquee.css.
 */
const Value = S.Struct({ $value: S.Finite });
const Spec = S.Struct({
  primitive: S.Struct({
    Room: S.Struct({
      seats: S.Struct({ max: Value }),
      chatDrawer: S.Struct({ maxMessages: Value }),
      reactionBurst: S.Struct({
        particles: Value,
        maxConcurrent: Value,
        durationMs: S.Struct({ $value: S.Struct({ value: S.Finite }) }),
      }),
    }),
  }),
});

const room = S.decodeUnknownSync(Spec)(raw).primitive.Room;

export const MarqueeLimits = {
  seatsMax: room.seats.max.$value,
  chatMaxMessages: room.chatDrawer.maxMessages.$value,
  reactionParticles: room.reactionBurst.particles.$value,
  reactionMaxConcurrent: room.reactionBurst.maxConcurrent.$value,
  reactionDurationMs: room.reactionBurst.durationMs.$value.value,
} as const;
