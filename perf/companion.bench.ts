import { bench, script } from "@hona/strobe";
import type { burst } from "./companion-target";

export default bench({
  targets: { companion: script("./companion-target.ts") },
  async setup(ctx) {
    await ctx.httpProbe({
      url: await ctx.call<string>("start"),
      cadenceMs: 25,
      maxInFlight: 64,
      expect: { jsonPath: { path: "$.ok", equals: true } },
    });
  },
  cases: {
    "ticket-and-card-burst": {
      primary: "cpu.work",
      metrics: [
        "run.duration",
        "cpu.main.busy",
        "js.heap.retained",
        "phase.burst",
        "count.tickets",
        "count.cards",
        "http.latency.p95",
        "http.timeouts",
        "http.errors",
      ],
      async run(ctx) {
        const result = await ctx.phase("burst", () =>
          ctx.call<Awaited<ReturnType<typeof burst>>>("burst"),
        );
        ctx.count("tickets", result.tickets);
        ctx.count("cards", result.cards);
      },
    },
  },
  teardown: (ctx) => ctx.call("stop"),
});
