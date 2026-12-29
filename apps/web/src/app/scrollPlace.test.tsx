import { afterAll, beforeAll, expect, test } from "bun:test";
import { Window } from "happy-dom";
import { useEffect } from "react";
import { useScrollPlace } from "./scrollPlace";

const page = new Window({ url: "http://127.0.0.1/", width: 1280, height: 800 });
const browser = {
  window: page,
  document: page.document,
  HTMLElement: page.HTMLElement,
  HTMLIFrameElement: page.HTMLIFrameElement,
  Event: page.Event,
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

function Area(props: { readonly page: string | undefined; readonly onBack: () => void }) {
  const { onBack } = props;
  // As the app does, which draws the page before the next listener runs.
  useEffect(() => {
    window.addEventListener("popstate", onBack);
    return () => window.removeEventListener("popstate", onBack);
  }, [onBack]);
  return <main {...useScrollPlace(props.page)} />;
}

const area = () => {
  const found = document.querySelector("main");
  if (found === null) throw new Error("The page area is not drawn.");
  return found;
};

test("a page opens at its top, Back returns to where it was left, and a player over it leaves it alone", async () => {
  const { act } = await import("react");
  const { flushSync } = await import("react-dom");
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const draw = () =>
    flushSync(() =>
      root.render(<Area page={window.location.pathname + window.location.search} onBack={draw} />),
    );
  const show = (address: string | undefined) =>
    act(async () => root.render(<Area page={address} onBack={draw} />));
  const scroll = (top: number) =>
    act(async () => {
      area().scrollTop = top;
      area().dispatchEvent(new Event("scroll"));
    });
  const step = (address: string) =>
    act(async () => {
      page.happyDOM.setURL(`http://127.0.0.1${address}`);
      window.dispatchEvent(new Event("popstate"));
    });

  await show("/");
  await scroll(500);
  await show("/hub?title=New");
  expect(area().scrollTop).toBe(0);
  await scroll(80);

  await show(undefined);
  expect(area().scrollTop).toBe(80);
  await show("/hub?title=New");
  expect(area().scrollTop).toBe(80);

  await step("/");
  expect(area().scrollTop).toBe(500);

  // The same page opened anew starts at its top.
  await show("/hub?title=New");
  expect(area().scrollTop).toBe(0);
  await act(async () => root.unmount());
});
