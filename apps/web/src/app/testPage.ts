/** A browser page for tests that click and scroll. */
import { afterAll, beforeAll } from "bun:test";
import { Window } from "happy-dom";

/** Gives the tests of this file a page of their own, as wide as a laptop's. */
export function testPage() {
  const page = new Window({ url: "http://127.0.0.1/", width: 1280, height: 800 });
  const browser = {
    window: page,
    document: page.document,
    history: page.history,
    navigator: page.navigator,
    devicePixelRatio: 1,
    HTMLElement: page.HTMLElement,
    HTMLIFrameElement: page.HTMLIFrameElement,
    HTMLMediaElement: page.HTMLMediaElement,
    Element: page.Element,
    Event: page.Event,
    MouseEvent: page.MouseEvent,
    PointerEvent: page.PointerEvent,
    KeyboardEvent: page.KeyboardEvent,
    IntersectionObserver: page.IntersectionObserver,
    requestAnimationFrame: page.requestAnimationFrame.bind(page),
    cancelAnimationFrame: page.cancelAnimationFrame.bind(page),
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
  return page;
}
