import { expect, test } from "bun:test";
import type { Channel } from "../client/library";
import { LiveView } from "./liveChannel";

const minute = 60_000;
const channel: Channel = { id: "c", title: "Sitcoms", vcn: "2" };
const program = (title: string, from: number, to: number) => ({
  title,
  episode: `${title} pilot`,
  code: "S3 · E4",
  summary: undefined,
  beginsAtMs: from * minute,
  endsAtMs: to * minute,
});
const guide = { channel, programs: [program("A", 0, 20), program("B", 20, 45)] };

test("a channel shows its program and how long the guide says is left", () => {
  const view = LiveView.of(channel, guide, 5 * minute, 5 * minute);
  expect(view).toEqual({
    title: "A",
    detail: { text: "A pilot", code: "S3 · E4" },
    meta: ["2 Sitcoms"],
    live: { label: "Live", fraction: 0.25, left: "15:00" },
  });
  expect(LiveView.of(channel, guide, 20 * minute, 20 * minute).title).toBe("B");
});

test("without a guide it is just the channel, live", () => {
  expect(LiveView.of(channel, undefined, 0, 0)).toEqual({
    title: "2 Sitcoms",
    meta: [],
    live: { label: "Live" },
  });
});

test("a paused channel stays with the program it was paused in", () => {
  const point = { atMs: 19 * minute, behindMs: 0, paused: true, newest: true };
  const now = 23 * minute;
  const moment = LiveView.moment(point, now);
  expect(moment).toBe(19 * minute);
  const view = LiveView.of(channel, guide, moment, now);
  expect(view.title).toBe("A");
  expect(view.live).toMatchObject({ label: "4:00 behind live", left: "1:00" });
  // Playing on, it stays that far behind.
  expect(
    LiveView.moment(
      { atMs: now, behindMs: 4 * minute, paused: false, newest: false },
      now + minute,
    ),
  ).toBe(20 * minute);
});

test("skipping back a little says how far, though a stream near live does not", () => {
  const now = 10 * minute;
  const label = (newest: boolean) =>
    LiveView.of(channel, guide, now - 24_000, now, newest).live.label;
  expect(label(true)).toBe("Live");
  expect(label(false)).toBe("0:24 behind live");
});
