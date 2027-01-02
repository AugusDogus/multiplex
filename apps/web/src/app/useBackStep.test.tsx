import { expect, test } from "bun:test";
import { act, useState } from "react";
import { testPage } from "./testPage";
import { useBackStep } from "./useBackStep";

const browser = testPage();

let drawer: { open: () => void; close: () => void; leave: () => Promise<void> };
function Drawer() {
  const [isOpen, setIsOpen] = useState(false);
  const step = useBackStep(isOpen, () => setIsOpen(false));
  drawer = {
    open: () => setIsOpen(true),
    close: () => setIsOpen(false),
    leave: step.leave,
  };
  return isOpen ? "List" : "Drawer";
}

const settle = () => act(() => new Promise<void>((done) => setTimeout(done, 30)));
const shown = () => document.body.textContent;

test("Back leads out of the list and not off the page, and closing leaves no step behind", async () => {
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const heard: string[] = [];
  window.addEventListener("popstate", () => heard.push(window.location.pathname));
  browser.history.pushState({ mpxDepth: 1 }, "", "/page");
  await act(async () => root.render(<Drawer />));

  await act(async () => drawer.open());
  expect(window.history.state).toMatchObject({ mpxDepth: 2 });
  await act(async () => window.history.back());
  await settle();
  expect(shown()).toBe("Drawer");
  expect(window.location.pathname).toBe("/page");

  await act(async () => drawer.open());
  await act(async () => drawer.close());
  await settle();
  expect(window.history.state).toEqual({ mpxDepth: 1 });

  await act(async () => drawer.open());
  await act(async () => drawer.leave());
  await settle();
  expect(window.history.state).toEqual({ mpxDepth: 1 });
  expect(shown()).toBe("Drawer");
  // The page under it never heard of any of that.
  expect(heard).toEqual([]);

  // Another page that takes the place of the step stays.
  await act(async () => drawer.open());
  window.history.replaceState({ mpxDepth: 2 }, "", "/home");
  await act(async () => root.unmount());
  await settle();
  expect(window.location.pathname).toBe("/home");
});
