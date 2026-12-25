import { bench, fixture, web, type AddInitScript, type FixtureInfo } from "@hona/strobe";
import { startEmulator } from "../packages/emulate/src/index";
import { signIn } from "./viewer";

const homeLink = '[data-slot="sidebar-content"] a[href="/"]';
const home = `body:has(${homeLink}[data-active="true"]) .mpx-tile`;
const movies = '[data-slot="sidebar"] a[href="/library?section=1"]';
// The phone header has its own search button, hidden at this width; only it is a shared Button.
const search = 'button[aria-label="Search or jump to"]:not([data-slot])';
const searchInput = 'input[aria-label="Search or jump to"]';
const poster = '.mpx-tile a[aria-label^="First Light"]';
const watch = '.mpx-tile button[aria-label="Watch Together First Light"]';
const startRoom = '[role="dialog"] [data-slot="dialog-footer"] button:last-child';
const lobby = '.mpx-room [data-seat][data-ready="true"]';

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
          await page.click(movies, {
            until: ['[aria-label="Library views"] button[aria-pressed="true"]', "animations"],
          });
        });
        await phase("search", async () => {
          await page.click(search, { until: searchInput });
          await page.type(searchInput, "light", {
            until: ['[role="listbox"] [id^="item-"][id$="-101"]', "frame"],
          });
        });
      },
      async reset({ page }) {
        await page.press("Escape", { until: "body:not(:has(dialog[open]))" });
        await page.click(homeLink, { until: home });
        await page.idle();
      },
    },
    "watch-together": {
      primary: "main.work",
      metrics: ["phase.join", "main.layout", "main.script", "net.requests"],
      async run({ page, phase }) {
        await phase("join", async () => {
          // The button shows only while the pointer is over its poster.
          await page.hover(poster);
          await page.click(watch, { until: [startRoom, "animations"] });
          await page.click(startRoom, { until: [lobby, "animations"] });
        });
      },
      async reset({ page }) {
        await page.click('.mpx-room button[aria-label="Leave Room"]', { until: home });
        await page.idle();
      },
    },
  },
});
