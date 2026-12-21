import { bench, fixture, web, type AddInitScript, type FixtureInfo } from "@hona/strobe";
import { startEmulator } from "../packages/emulate/src/index";
import { signIn } from "./viewer";

const home = ".mpx-hero";
const watch = '.mpx-hero button[data-variant="secondary"]';
const movies = '[data-mpx-shelf="shelf-1"] .mpx-shelf__link';
const startRoom = 'dialog[open] .web-actions button[data-variant="primary"]';

async function seed(origin: string, addInitScript: AddInitScript) {
  const { session } = await signIn(origin, "browser");
  await addInitScript((saved) => localStorage.setItem("mpx.session", JSON.stringify(saved)), {
    mode: "Emulator",
    origin,
    token: session.token,
  });
}

// Strobe 0.44.1 repeats launch.before with the stopped fixture's PID for attribution.
// Start a fresh emulator for that profile, outside the browser being measured.
let launchFixture: FixtureInfo | undefined;
let attributionEmulator: ReturnType<typeof startEmulator> | undefined;

export default bench({
  fixture: fixture("bun fixture.ts {port}", { ready: "http://127.0.0.1:{port}/emulate/status" }),
  targets: {
    web: web({
      viewport: { width: 1366, height: 768 },
      async prepare(ctx) {
        if (ctx.case !== "cold-launch") return;
        const origin = attributionEmulator?.url.origin ?? launchFixture?.url;
        if (!origin) throw new Error("Missing emulator for cold launch");
        await seed(origin, ctx.addInitScript);
      },
      async teardown() {
        await attributionEmulator?.stop();
        attributionEmulator = undefined;
      },
    }),
  },
  async setup(ctx) {
    if (ctx.case === "cold-launch") return;
    if (!ctx.fixture) throw new Error("Strobe did not start the emulator fixture");
    await seed(ctx.fixture.url, ctx.addInitScript);
    await ctx.page.goto("/", { until: home });
    await ctx.page.idle();
  },
  cases: {
    "cold-launch": {
      primary: "launch.ready",
      launch: {
        before({ fixture: emulator }) {
          if (!emulator) throw new Error("Strobe did not start the emulator fixture");
          if (emulator.pid === launchFixture?.pid) attributionEmulator = startEmulator(0);
          launchFixture = emulator;
        },
        until: home,
        timeout: 15000,
      },
    },
    "library-search": {
      primary: "main.work",
      metrics: ["phase.browse", "phase.search", "main.layout", "main.script", "net.requests"],
      async run({ page, phase }) {
        await phase("browse", async () => {
          await page.scroll("body", { by: 450, speed: 1600 });
          await page.click(movies, { until: ".web-library .mpx-tile" });
        });
        await phase("search", async () => {
          await page.click('[aria-label="Search"]', { until: 'input[type="search"]' });
          await page.type('input[type="search"]', "light", {
            until: ['.web-search .mpx-tile[aria-label^="First Light"]', "frame"],
          });
        });
      },
      async reset({ page }) {
        await page.click('dialog[open] [aria-label="Close"]', {
          until: "body:not(:has(dialog[open]))",
        });
        await page.click('[aria-label="Back to Home"]', { until: home });
        await page.idle();
      },
    },
    "watch-together": {
      primary: "main.work",
      metrics: ["phase.join", "phase.chat", "main.layout", "main.script", "net.requests"],
      async run({ page, phase }) {
        await phase("join", async () => {
          await page.click(watch, { until: [startRoom, "animations"] });
          await page.click(startRoom, { until: [".mpx-room .mpx-seat", "animations"] });
          await page.click(".mpx-room button[aria-pressed]", {
            until: '.mpx-seat[data-ready="true"]',
          });
        });
        await phase("chat", async () => {
          await page.type('input[aria-label="Message"]', "Ready");
          await page.press("Enter", { until: ['.mpx-chat__message[data-you="true"]', "frame"] });
        });
      },
      async reset({ page }) {
        await page.click('.mpx-room__actions button[data-variant="ghost"]', {
          until: "body:not(:has(dialog[open]))",
        });
        await page.idle();
      },
    },
  },
});
