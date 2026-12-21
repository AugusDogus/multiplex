import { describe, expect, test } from "bun:test";
import { onPageExit } from "./pageExit";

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
