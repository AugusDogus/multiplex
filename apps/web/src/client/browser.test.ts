import { afterEach, expect, test } from "bun:test";
import { browserMediaEnvironment } from "./browser";

const names = ["window", "document", "MediaSource", "ManagedMediaSource"] as const;
const before = names.map(
  (name) => [name, Object.getOwnPropertyDescriptor(globalThis, name)] as const,
);

afterEach(() => {
  for (const [name, was] of before) {
    Reflect.deleteProperty(globalThis, name);
    if (was !== undefined) Object.defineProperty(globalThis, name, was);
  }
});

const put = (name: (typeof names)[number], value: unknown) =>
  Object.defineProperty(globalThis, name, { value, configurable: true });

test("an iPhone, which has only the managed kind of media source, gets the player that keeps time", () => {
  put("window", { matchMedia: () => ({ matches: false }) });
  put("document", { createElement: () => ({ canPlayType: () => "maybe" }) });
  const plays = { isTypeSupported: () => true };
  const supported = ([usual, managed]: readonly [unknown, unknown]) => {
    put("MediaSource", usual);
    put("ManagedMediaSource", managed);
    return browserMediaEnvironment().mseSupported;
  };
  const cases = [
    [plays, undefined],
    [undefined, plays],
    [undefined, { isTypeSupported: () => false }],
    [undefined, undefined],
  ] as const;
  expect(cases.map(supported)).toEqual([true, true, false, false]);
});
