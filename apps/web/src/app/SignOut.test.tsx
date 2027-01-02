import { expect, test } from "bun:test";
import { Storage } from "./storage";
import { testPage } from "./testPage";

const browser = testPage();
for (const name of ["localStorage", "MutationObserver", "Node", "ResizeObserver"] as const)
  Object.defineProperty(globalThis, name, { value: browser[name], configurable: true });
Object.defineProperty(globalThis, "getComputedStyle", {
  value: browser.getComputedStyle.bind(browser),
  configurable: true,
});

const press = (name: string) => {
  const button = [...document.querySelectorAll("button")].find((one) => one.textContent === name);
  if (button === undefined) throw new Error(`There is no ${name} button.`);
  button.click();
};
const pause = () => new Promise((done) => setTimeout(done, 30));
const question = () => document.querySelector('[role="dialog"]')?.textContent;

test("signing out asks first, and says what goes and what stays", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  // Its dialog looks for a page as it is imported.
  const { useSignOut } = await import("./SignOut");
  let signedOut = 0;
  function Menu() {
    const { ask, dialog } = useSignOut(() => (signedOut += 1));
    return (
      <>
        <button type="button" onClick={ask}>
          Leave
        </button>
        {dialog}
      </>
    );
  }
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  await act(async () => root.render(<Menu />));
  await act(async () => {
    press("Leave");
    await pause();
  });
  expect(question()).toContain("This browser forgets your sign-in");
  expect(question()).toContain("Files you downloaded");
  expect(question()).not.toContain("where you stopped");
  await act(async () => {
    press("Cancel");
    await pause();
  });
  expect(signedOut).toBe(0);
  expect(question()).toBeUndefined();

  // Only when there is something that the server was never told.
  Storage.saveUnsentPlaces("[]");
  await act(async () => {
    press("Leave");
    await pause();
  });
  expect(question()).toContain("where you stopped");
  await act(async () => press("Sign Out"));
  expect(signedOut).toBe(1);
  Storage.saveUnsentPlaces(null);
  await act(async () => root.unmount());
});
