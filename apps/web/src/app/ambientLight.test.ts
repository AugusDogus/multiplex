import { afterAll, beforeAll, beforeEach, expect, test } from "bun:test";
import { Window } from "happy-dom";
import { watchLight } from "./ambientLight";

const page = new Window({ url: "http://127.0.0.1/" });
const browser = {
  window: page,
  document: page.document,
  Element: page.Element,
  Event: page.Event,
  PointerEvent: page.PointerEvent,
  HTMLImageElement: page.HTMLImageElement,
};
const before = new Map(
  Object.keys(browser).map((name) => [name, Object.getOwnPropertyDescriptor(globalThis, name)]),
);
beforeAll(() => {
  Object.assign(globalThis, browser);
});
afterAll(async () => {
  for (const [name, descriptor] of before) {
    if (descriptor) Object.defineProperty(globalThis, name, descriptor);
    else Reflect.deleteProperty(globalThis, name);
  }
  await page.happyDOM.close();
});

let calm = false;
beforeEach(() => {
  calm = false;
  Object.assign(page, { matchMedia: () => ({ matches: calm }) });
  document.body.innerHTML = ["one", "two"]
    .map((name) => `<div class="mpx-tile"><a href="#"><img src="/${name}.jpg"></a></div>`)
    .join("");
  for (const picture of document.querySelectorAll("img")) {
    Object.defineProperty(picture, "naturalWidth", { value: 320 });
    Object.defineProperty(picture, "currentSrc", { value: picture.src });
  }
});

const pictures = () => [...document.querySelectorAll("img")];
const settled = () => Bun.sleep(180);
const point = (picture: Element | undefined, pointerType: string) =>
  picture?.dispatchEvent(new PointerEvent("pointerover", { bubbles: true, pointerType }));

test("a poster lights the page once it is there, and another when the pointer rests on it", async () => {
  const lights: string[] = [];
  const stop = watchLight(document.body, (src) => lights.push(src));
  const [one, two] = pictures();
  one?.dispatchEvent(new Event("load"));
  await settled();
  expect(lights).toEqual(["http://127.0.0.1/one.jpg"]);

  point(one, "mouse");
  point(two, "mouse");
  await settled();
  expect(lights).toEqual(["http://127.0.0.1/one.jpg", "http://127.0.0.1/two.jpg"]);

  // What the viewer chose stays, whatever loads after it.
  one?.dispatchEvent(new Event("load"));
  await settled();
  expect(lights).toHaveLength(2);
  stop();
});

test("a finger that scrolls does not change the light, and neither does a pointer with less motion", async () => {
  const lights: string[] = [];
  const stop = watchLight(document.body, (src) => lights.push(src));
  point(pictures()[1], "touch");
  calm = true;
  await settled();
  expect(lights).toEqual([]);
  stop();

  const calmly = watchLight(document.body, (src) => lights.push(src));
  point(pictures()[1], "mouse");
  await settled();
  expect(lights).toEqual([]);
  calmly();
});
