import { afterAll, beforeAll, expect, test } from "bun:test";
import { isValidElement } from "react";
import type { Confirm } from "../components/v1/Confirm";
import { Storage } from "./storage";
import { useSignOut } from "./SignOut";
import { testPage } from "./testPage";

const browser = testPage();
beforeAll(() => {
  Object.defineProperty(globalThis, "localStorage", {
    value: browser.localStorage,
    configurable: true,
  });
});
afterAll(() => void Reflect.deleteProperty(globalThis, "localStorage"));

test("signing out asks first, and only says more when something would be lost", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  let signedOut = 0;
  let now: ReturnType<typeof useSignOut> | undefined;
  function App() {
    now = useSignOut(() => (signedOut += 1));
    return null;
  }
  /** What is asked, if anything is. */
  const question = () =>
    isValidElement<Parameters<typeof Confirm>[0]>(now?.dialog) ? now.dialog.props : undefined;
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  await act(async () => root.render(<App />));
  expect(question()).toBeUndefined();

  await act(async () => now?.ask());
  expect(question()).toMatchObject({ title: "Sign out of Multiplex?", action: "Sign Out" });
  expect(question()?.text).toBeUndefined();
  await act(async () => question()?.onClose());
  expect(question()).toBeUndefined();
  expect(signedOut).toBe(0);

  // Only when there is something that the server was never told.
  Storage.saveUnsentPlaces("[]");
  await act(async () => now?.ask());
  expect(question()?.text).toContain("Where you stopped while your server was away");
  await act(async () => question()?.onConfirm());
  expect(signedOut).toBe(1);
  Storage.saveUnsentPlaces(null);
  await act(async () => root.unmount());
});
