import { bench, script } from "@hona/strobe";
import type { storm } from "./syncplay-target";

export default bench({
  targets: { syncplay: script("./syncplay-target.ts") },
  async setup(ctx) {
    await ctx.httpProbe({
      url: await ctx.call<string>("start"),
      cadenceMs: 10,
      maxInFlight: 128,
      expect: { jsonPath: { path: "$.machineIdentifier", equals: "multiplex-local-pms" } },
    });
  },
  cases: {
    "room-storm": {
      primary: "cpu.work",
      metrics: [
        "run.duration",
        "cpu.main.busy",
        "js.heap.retained",
        "phase.storm",
        "phase.cleanup",
        "count.rooms",
        "count.frames",
        "http.latency.p95",
        "http.timeouts",
        "http.errors",
      ],
      async run(ctx) {
        const result = await ctx.phase("storm", () =>
          ctx.call<Awaited<ReturnType<typeof storm>>>("storm"),
        );
        ctx.count("rooms", result.rooms);
        ctx.count("frames", result.frames);
        await ctx.phase("cleanup", () => ctx.call("verifyCleanup"));
      },
    },
  },
  teardown: (ctx) => ctx.call("stop"),
});
