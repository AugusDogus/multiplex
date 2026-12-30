import { afterAll, beforeAll, expect, test } from "bun:test";
import { Window } from "happy-dom";
import { Problem } from "../client/problem";
import { Dock } from "./Dock";
import { type Notices, useNotice } from "./useNotice";

const page = new Window({ url: "http://127.0.0.1/", width: 1280, height: 800 });
const browser = {
  window: page,
  document: page.document,
  HTMLElement: page.HTMLElement,
  HTMLIFrameElement: page.HTMLIFrameElement,
  Event: page.Event,
  IS_REACT_ACT_ENVIRONMENT: true,
};
const before = new Map(
  Object.keys(browser).map((name) => [name, Object.getOwnPropertyDescriptor(globalThis, name)]),
);
beforeAll(() => {
  for (const [name, value] of Object.entries(browser))
    Object.defineProperty(globalThis, name, { value, configurable: true, writable: true });
});
afterAll(async () => {
  for (const [name, was] of before)
    if (was === undefined) Reflect.deleteProperty(globalThis, name);
    else Object.defineProperty(globalThis, name, was);
  await page.happyDOM.close();
});

test("what was done is said beside a problem, and settles only the one it is about", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  let notices: Notices | undefined;
  function Page() {
    notices = useNotice();
    return <Dock notices={notices}>Music</Dock>;
  }
  const place = document.createElement("div");
  document.body.append(place);
  const root = createRoot(place);
  const said = () => place.querySelector("[role=status]")?.textContent;
  const wrong = () => place.querySelector("[role=alert]")?.textContent ?? "";

  await act(() => root.render(<Page />));
  expect(said()).toBe("");

  await act(() => notices?.say("Watched", Problem.say("First Light was not marked watched.")));
  await act(() => notices?.tell("Watchlist", "Added to your watchlist"));
  expect(said()).toBe("Added to your watchlist");
  expect(wrong()).toContain("First Light was not marked watched.");

  await act(() => notices?.tell("Watched", "Marked as watched"));
  expect(said()).toBe("Marked as watched");
  expect(wrong()).toBe("");

  // What went well before does not stand beside what goes wrong now.
  await act(() => notices?.say("Watched", Problem.say("First Light was not marked unwatched.")));
  expect(said()).toBe("");
  expect(wrong()).toContain("not marked unwatched");

  await act(() => notices?.tell("Watched", "Marked as unwatched"));
  await act(() => notices?.forget());
  expect(said()).toBe("");
  await act(() => root.unmount());
});
