import { Schema as S } from "effect";
import raw from "../../../../../spec/tokens/multiplex.tokens.json";

/**
 * The few Multiplex token values that drive behaviour rather than styling (counts and bounds),
 * read from the DTCG source so JS never duplicates a token. Styling stays in multiplex.css.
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

export const MultiplexLimits = {
  seatsMax: room.seats.max.$value,
  chatMaxMessages: room.chatDrawer.maxMessages.$value,
  reactionParticles: room.reactionBurst.particles.$value,
  reactionMaxConcurrent: room.reactionBurst.maxConcurrent.$value,
  reactionDurationMs: room.reactionBurst.durationMs.$value.value,
} as const;
