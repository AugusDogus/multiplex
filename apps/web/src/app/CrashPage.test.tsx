import { afterAll, beforeAll, expect, spyOn, test } from "bun:test";
import { Window } from "happy-dom";
import { CrashGuard } from "./CrashPage";

const page = new Window({ url: "http://127.0.0.1/library", width: 1280, height: 800 });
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

function Broken(): never {
  throw new Error("no such shelf");
}

test("a crash says so and starts over on Try Again and on Back", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const log = spyOn(console, "error").mockImplementation(() => {});
  let startedOver = 0;
  const startOver = () => {
    startedOver += 1;
  };
  const place = document.createElement("div");
  document.body.append(place);
  const root = createRoot(place);

  await act(() => root.render(<CrashGuard onStartOver={startOver}>Movies</CrashGuard>));
  expect(place.textContent).toBe("Movies");

  await act(() =>
    root.render(
      <CrashGuard onStartOver={startOver}>
        <Broken />
      </CrashGuard>,
    ),
  );
  expect(place.querySelector("h1")?.textContent).toBe("Something went wrong");
  expect(place.textContent).toContain("Error: no such shelf");
  expect(place.querySelector("a")?.getAttribute("href")).toBe("/");

  await act(() => place.querySelector("button")?.click());
  expect(startedOver).toBe(1);
  await act(() => void window.dispatchEvent(new Event("popstate")));
  expect(startedOver).toBe(2);

  await act(() => root.unmount());
  log.mockRestore();
});
