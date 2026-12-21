import { bench, cli, fixture } from "@hona/strobe";

// The shared Strobe build serves the web app. Build Rune per variant and
// measure the release process through HLS decode and player rendering.
export default bench({
  fixture: fixture("bun fixture.ts {port}", { ready: "http://127.0.0.1:{port}/emulate/status" }),
  targets: {
    desktop: cli(
      './target/release/mpx-desktop --emulator {fixture.url} --rating-key 101 --snap-player "{fixture.home}/player.png"',
      { build: "cargo build --release -p mpx-desktop", env: { MPX_PLEX_TOKEN: "" } },
    ),
  },
  cases: {
    "first-frame": {
      primary: "cpu.work",
      metrics: ["run.duration", "memory.peak"],
      run: (ctx) => ctx.exec(),
    },
  },
});
