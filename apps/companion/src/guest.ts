import { createHmac, randomBytes, randomUUID, timingSafeEqual } from "node:crypto";
import { defineContract, implement } from "@multiplex/capability";
import { Cache, Clock, Effect, Option, Result, Schema as S } from "effect";
import { Label, RatingKey, RoomId } from "./fields";

const maxLifetime = 4 * 60 * 60;
const MaxUses = S.Int.check(S.isBetween({ minimum: 1, maximum: 32 }));
const scopeFields = {
  roomId: RoomId,
  serverId: S.String.check(S.isPattern(/^[A-Za-z0-9_-]{1,128}$/)),
  ratingKey: RatingKey,
  guestLabel: Label,
};
const Scope = S.Struct({ ...scopeFields, maxUses: MaxUses });
const Claims = S.Struct({ id: S.String, scope: Scope, expiresAt: S.Int });
const decode = S.decodeUnknownResult(S.fromJsonString(Claims), { onExcessProperty: "error" });
const issue = defineContract({
  name: "companion.issueGuestTicket",
  description: "Issue a short-lived invitation to one room and Plex item.",
  input: S.Struct({
    ...scopeFields,
    maxUses: S.optionalKey(MaxUses),
    ttlSeconds: S.optionalKey(S.Int.check(S.isBetween({ minimum: 1, maximum: maxLifetime }))),
  }),
  output: S.Struct({ ticket: S.String, expiresAt: S.Int }),
  error: S.Never,
});
const InvalidTicket = S.TaggedStruct("InvalidTicket", {});
const ExpiredTicket = S.TaggedStruct("ExpiredTicket", {});
const SpentTicket = S.TaggedStruct("SpentTicket", {});
const verify = defineContract({
  name: "companion.verifyGuestTicket",
  description: "Redeem one use and return the signed scope.",
  input: S.Struct({ ticket: S.String.check(S.isMaxLength(4096)) }),
  output: S.Struct({ scope: Scope, expiresAt: S.Int, remainingUses: S.Int }),
  error: S.Union([InvalidTicket, ExpiredTicket, SpentTicket]),
});

export const guestCapabilities = Effect.gen(function* () {
  // The signing key and redemption state share a lifetime. Restart invalidates both.
  const key = randomBytes(32);
  const sign = (payload: string) => createHmac("sha256", key).update(payload).digest("base64url");
  const uses = yield* Cache.make<string, { remaining: number } | undefined>({
    capacity: 4096,
    timeToLive: maxLifetime * 1000,
    lookup: () => Effect.succeed(undefined),
  });

  return [
    implement(issue, ({ ttlSeconds = 900, maxUses = 1, ...fields }) =>
      Effect.gen(function* () {
        const expiresAt = (yield* Clock.currentTimeMillis) + ttlSeconds * 1000;
        const id = randomUUID();
        const claims = { id, scope: { ...fields, maxUses }, expiresAt };
        const payload = Buffer.from(JSON.stringify(claims)).toString("base64url");
        yield* Cache.set(uses, id, { remaining: maxUses });
        return { ticket: payload + "." + sign(payload), expiresAt };
      }),
    ),
    implement(verify, ({ ticket }) =>
      Effect.gen(function* () {
        const match = /^([\w-]+)\.([\w-]{43})$/.exec(ticket);
        const payload = match?.[1],
          signature = match?.[2];
        if (
          !payload ||
          !signature ||
          !timingSafeEqual(Buffer.from(signature), Buffer.from(sign(payload)))
        )
          return yield* Effect.fail(InvalidTicket.make({}));
        const result = decode(Buffer.from(payload, "base64url").toString());
        if (Result.isFailure(result)) return yield* Effect.fail(InvalidTicket.make({}));
        const { id, scope, expiresAt } = result.success;
        const state = Option.getOrUndefined(yield* Cache.getOption(uses, id));
        if ((yield* Clock.currentTimeMillis) >= expiresAt)
          return yield* Effect.fail(ExpiredTicket.make({}));
        // Never reconstruct an evicted budget. Check and decrement without yielding.
        if (!state || state.remaining === 0) return yield* Effect.fail(SpentTicket.make({}));
        return { scope, expiresAt, remainingUses: --state.remaining };
      }),
    ),
  ];
});
