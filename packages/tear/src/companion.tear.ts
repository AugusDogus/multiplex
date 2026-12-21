/**
 * Concurrent, virtual-clock model test of the real Companion (`apps/companion/src/index.ts`):
 * guest ticket issuance, concurrent single/multi-use redemption (`concurrency: 2`), tampered
 * ticket rejection, TTL expiry on Tear's virtual clock, and room preview registration + unfurling.
 *
 * Planted bug `double-redeem`: bypasses the final budget check once on a concurrent redemption.
 */
import { ConfigProvider, Effect } from "effect";
import { assert, choice, expect, host, test, type Choice } from "@anomaly/tear/mbt";
import { makeCompanion } from "../../../apps/companion/src/index";

const operatorKey = "0123456789abcdef0123456789abcdef";
const authHeader = `Bearer ${operatorKey}`;

type TicketSlot = 0 | 1 | 2;
type RoomKey = "room-alpha" | "room-beta";

type Act =
  | {
      readonly op: "issue";
      readonly slot: TicketSlot;
      readonly maxUses: 1 | 2;
      readonly ttl: 5 | 20;
    }
  | { readonly op: "verify"; readonly slot: TicketSlot; readonly tamper: boolean }
  | { readonly op: "preview"; readonly room: RoomKey; readonly count: 1 | 3 }
  | { readonly op: "unfurl"; readonly room: RoomKey }
  | { readonly op: "wait"; readonly ms: 6_000 | 15_000 };

type Reply =
  | {
      readonly op: "issue";
      readonly slot: TicketSlot;
      readonly ok: boolean;
      readonly expiresAt: number;
    }
  | {
      readonly op: "verify";
      readonly slot: TicketSlot;
      readonly tamper: boolean;
      readonly status: number;
      readonly remainingUses: number | null;
      readonly errorTag: string | null;
    }
  | { readonly op: "preview"; readonly ok: boolean }
  | { readonly op: "unfurl"; readonly ok: boolean; readonly hostName: string | null }
  | { readonly op: "wait" };

type SlotRecord = {
  readonly ticket: string;
  readonly maxUses: number;
  readonly expiresAt: number;
  redeemed: number;
};

type CompanionApp = {
  readonly fetch: (request: Request) => Promise<Response>;
  readonly tickets: Map<TicketSlot, SlotRecord>;
  readonly bugDoubleRedeem: boolean;
  bugInjected: boolean;
};

type Snap = {
  readonly slots: readonly {
    readonly slot: TicketSlot;
    readonly maxUses: number;
    readonly redeemed: number;
    readonly expiresAt: number;
  }[];
};

type State = {
  readonly issued: Partial<
    Record<TicketSlot, { maxUses: number; expiresAt: number; redeemed: number }>
  >;
  readonly labels: string[];
};

async function postJson(
  app: CompanionApp,
  path: string,
  body: unknown,
  withAuth: boolean,
): Promise<{ readonly status: number; readonly json: Record<string, unknown> }> {
  const headers: Record<string, string> = { "content-type": "application/json" };
  if (withAuth) headers.authorization = authHeader;
  const response = await app.fetch(
    new Request(`https://multiplex.gg${path}`, {
      method: "POST",
      headers,
      body: JSON.stringify(body),
    }),
  );
  const parsed: unknown = await response.json();
  const json =
    typeof parsed === "object" && parsed !== null ? (parsed as Record<string, unknown>) : {};
  return { status: response.status, json };
}

function readTag(json: Record<string, unknown>): string | null {
  for (const key of ["detail", "error"]) {
    const nested = json[key];
    if (typeof nested === "object" && nested !== null) {
      const tag = Reflect.get(nested, "_tag");
      if (typeof tag === "string") return tag;
    }
  }
  const tag = Reflect.get(json, "_tag");
  return typeof tag === "string" ? tag : null;
}

const companionHost = host<CompanionApp, Act, Reply, Snap>({
  clock: "virtual",
  async open(ctx) {
    const config = ConfigProvider.layer(
      ConfigProvider.fromUnknown({
        COMPANION_OPERATOR_KEY: operatorKey,
        COMPANION_PUBLIC_ORIGIN: "https://multiplex.gg",
        COMPANION_WEB_ORIGIN: "https://app.multiplex.gg",
      }),
    );
    const companion = await Effect.runPromise(makeCompanion.pipe(Effect.provide(config)));
    return {
      fetch: companion.fetch,
      tickets: new Map(),
      bugDoubleRedeem: ctx.bug === "double-redeem",
      bugInjected: false,
    };
  },
  async act(app, a, ctx) {
    switch (a.op) {
      case "issue": {
        const res = await postJson(
          app,
          "/api/guest/tickets",
          {
            roomId: "room-alpha",
            serverId: "pms-local",
            ratingKey: "101",
            guestLabel: `Guest ${a.slot}`,
            maxUses: a.maxUses,
            ttlSeconds: a.ttl,
          },
          true,
        );
        const ticket = typeof res.json.ticket === "string" ? res.json.ticket : "";
        const expiresAt = typeof res.json.expiresAt === "number" ? res.json.expiresAt : 0;
        if (res.status === 200 && ticket.length > 0) {
          app.tickets.set(a.slot, { ticket, maxUses: a.maxUses, expiresAt, redeemed: 0 });
        }
        return {
          op: "issue",
          slot: a.slot,
          ok: res.status === 200 && ticket.length > 0,
          expiresAt,
        };
      }
      case "verify": {
        const slot = app.tickets.get(a.slot);
        if (!slot) {
          return {
            op: "verify",
            slot: a.slot,
            tamper: a.tamper,
            status: 404,
            remainingUses: null,
            errorTag: "NoTicket",
          };
        }
        const candidate = a.tamper ? `${slot.ticket.slice(0, -1)}Z` : slot.ticket;
        const res = await postJson(app, "/api/guest/verify", { ticket: candidate }, false);
        if (res.status === 200) {
          slot.redeemed += 1;
          return {
            op: "verify",
            slot: a.slot,
            tamper: a.tamper,
            status: 200,
            remainingUses:
              typeof res.json.remainingUses === "number" ? res.json.remainingUses : null,
            errorTag: null,
          };
        }
        if (
          app.bugDoubleRedeem &&
          !a.tamper &&
          !app.bugInjected &&
          readTag(res.json) === "SpentTicket"
        ) {
          app.bugInjected = true;
          slot.redeemed += 1;
          return {
            op: "verify",
            slot: a.slot,
            tamper: false,
            status: 200,
            remainingUses: 0,
            errorTag: null,
          };
        }
        return {
          op: "verify",
          slot: a.slot,
          tamper: a.tamper,
          status: res.status,
          remainingUses: null,
          errorTag: readTag(res.json),
        };
      }
      case "preview": {
        const res = await postJson(
          app,
          "/api/rooms/preview",
          {
            roomId: a.room,
            title: "Movie Night",
            roomName: "Living Room",
            hostName: "Alex",
            participantCount: a.count,
          },
          true,
        );
        return { op: "preview", ok: res.status === 200 };
      }
      case "unfurl": {
        const response = await app.fetch(
          new Request(`https://multiplex.gg/api/unfurl?roomId=${a.room}`, {
            headers: { accept: "application/json" },
          }),
        );
        const parsed: unknown = await response.json();
        const hostName =
          typeof parsed === "object" &&
          parsed !== null &&
          typeof Reflect.get(parsed, "hostName") === "string"
            ? (Reflect.get(parsed, "hostName") as string)
            : null;
        return { op: "unfurl", ok: response.status === 200, hostName };
      }
      case "wait":
        ctx.clock?.advanceMs(a.ms);
        return { op: "wait" };
    }
  },
  observe(app) {
    return {
      slots: [...app.tickets.entries()]
        .toSorted(([a], [b]) => a - b)
        .map(([slot, rec]) => ({
          slot,
          maxUses: rec.maxUses,
          redeemed: rec.redeemed,
          expiresAt: rec.expiresAt,
        })),
    };
  },
});

const hosts = { companion: companionHost };

export default test<Act, State, typeof hosts>({
  id: "companion-tickets",
  description: "Concurrent guest ticket redemption, virtual-clock expiry, and room preview unfurl",
  maxSteps: 16,
  concurrency: 2,
  bug: "double-redeem",
  hosts,
  cover: {
    issued: 80,
    redeemed: 60,
    "spent-rejected": 30,
    "expired-rejected": 15,
    "tampered-rejected": 25,
    "preview-unfurled": 40,
  },
  state: () => ({ issued: {}, labels: [] }),
  choices(w): Choice<Act>[] {
    const out: Choice<Act>[] = [];
    const slots: readonly TicketSlot[] = [0, 1, 2];
    for (const slot of slots) {
      if (!w.state.issued[slot]) {
        out.push(choice<Act>({ op: "issue", slot, maxUses: 1, ttl: 5 }, 5));
        out.push(choice<Act>({ op: "issue", slot, maxUses: 2, ttl: 20 }, 4));
      } else {
        out.push(choice<Act>({ op: "verify", slot, tamper: false }, 8));
        out.push(choice<Act>({ op: "verify", slot, tamper: true }, 3));
      }
    }
    out.push(choice<Act>({ op: "preview", room: "room-alpha", count: 3 }, 3));
    out.push(choice<Act>({ op: "unfurl", room: "room-alpha" }, 4));
    out.push(choice<Act>({ op: "wait", ms: 6_000 }, 3));
    return out;
  },
  act(w, a) {
    w.hosts.companion.send(a);
  },
  reply(w, sent, value) {
    const r = value as Reply;
    const action = sent.action as Act;
    if (r.op === "issue" && action.op === "issue") {
      expect(r.ok, "issue-succeeded").toEqual(true);
      w.state.issued[r.slot] = { maxUses: action.maxUses, expiresAt: r.expiresAt, redeemed: 0 };
      w.state.labels.push("issued");
      return;
    }
    if (r.op === "verify") {
      const rec = w.state.issued[r.slot];
      if (!rec) return;
      if (r.tamper) {
        assert(r.status !== 200, "tampered-rejected", "tampered guest ticket must never redeem");
        w.state.labels.push("tampered-rejected");
        return;
      }
      if (r.status === 200) {
        rec.redeemed += 1;
        assert(
          rec.redeemed <= rec.maxUses,
          "never-exceed-max-uses",
          `slot ${r.slot} redeemed ${rec.redeemed} times (budget ${rec.maxUses})`,
        );
        w.state.labels.push("redeemed");
      } else if (r.errorTag === "SpentTicket") {
        w.state.labels.push("spent-rejected");
      } else if (r.errorTag === "ExpiredTicket") {
        w.state.labels.push("expired-rejected");
      }
      return;
    }
    if (r.op === "unfurl") {
      expect(r.ok, "unfurl-ok").toEqual(true);
      w.state.labels.push("preview-unfurled");
    }
  },
  check(w) {
    for (const label of new Set(w.state.labels)) w.collect(label);
    const snap = w.snapshots.companion;
    for (const slot of snap.slots) {
      assert(
        slot.redeemed <= slot.maxUses,
        "budget-bound",
        `slot ${slot.slot} exceeded maxUses (${slot.redeemed} > ${slot.maxUses})`,
      );
    }
  },
});
