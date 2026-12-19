import { describe, expect, test } from "bun:test";
import { DeepLink } from "./deepLink";
import { onPageExit } from "./pageExit";

describe("incoming room links", () => {
  test("?roomId=, /r/<id> and /watch/<id> open a room", () => {
    expect(DeepLink.parse("https://app.multiplex.gg/?roomId=film-night_2")).toEqual({
      kind: "Room",
      roomId: "film-night_2",
    });
    expect(DeepLink.parse("https://app.multiplex.gg/r/abc123")).toEqual({
      kind: "Room",
      roomId: "abc123",
    });
    expect(DeepLink.parse("https://app.multiplex.gg/watch/abc123/")).toEqual({
      kind: "Room",
      roomId: "abc123",
    });
  });

  test("anything outside the companion's room-id pattern is ignored", () => {
    expect(DeepLink.parse("https://app.multiplex.gg/")).toBeUndefined();
    expect(DeepLink.parse("https://app.multiplex.gg/?roomId=")).toBeUndefined();
    expect(DeepLink.parse("https://app.multiplex.gg/?roomId=%3Cscript%3E")).toBeUndefined();
    expect(DeepLink.parse("https://app.multiplex.gg/r/a%2Fb")).toBeUndefined();
    expect(DeepLink.parse(`https://app.multiplex.gg/r/${"x".repeat(129)}`)).toBeUndefined();
    expect(DeepLink.parse("not a url")).toBeUndefined();
  });

  test("stripping removes only the room link, keeping other query and hash", () => {
    expect(DeepLink.strip("https://app.multiplex.gg/?roomId=abc&theme=dark#top")).toBe(
      "/?theme=dark#top",
    );
    expect(DeepLink.strip("https://app.multiplex.gg/r/abc")).toBe("/");
    expect(DeepLink.strip("https://app.multiplex.gg/library?x=1")).toBe("/library?x=1");
  });
});

describe("page exit", () => {
  test("pagehide flushes; a back/forward-cache restore resumes; removal detaches both", () => {
    const target = new EventTarget();
    const seen: string[] = [];
    const detach = onPageExit(target, {
      flush: () => seen.push("flush"),
      resume: () => seen.push("resume"),
    });
    target.dispatchEvent(new Event("pagehide"));
    target.dispatchEvent(new Event("pageshow"));
    target.dispatchEvent(Object.assign(new Event("pageshow"), { persisted: true }));
    expect(seen).toEqual(["flush", "resume"]);
    detach();
    target.dispatchEvent(new Event("pagehide"));
    expect(seen).toEqual(["flush", "resume"]);
  });
});
