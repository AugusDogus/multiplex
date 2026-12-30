import { expect, test } from "bun:test";
import { testPage } from "./testPage";
import { useRest } from "./useRest";

testPage();

function Thing(props: { readonly onRest: () => void }) {
  return <button type="button" {...useRest(props.onRest)} />;
}
const pause = (ms: number) => new Promise((done) => setTimeout(done, ms));

test("only a mouse that stays on something, on a page that stands still, counts", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  let rests = 0;
  await act(async () => root.render(<Thing onRest={() => (rests += 1)} />));
  const button = document.querySelector("button");
  // React makes "enter" out of "over" and "out".
  const point = (type: "pointerover" | "pointerout", pointerType: string) =>
    button?.dispatchEvent(new PointerEvent(type, { bubbles: true, pointerType }));

  point("pointerover", "touch");
  await pause(180);
  expect(rests).toBe(0);
  point("pointerout", "touch");

  point("pointerover", "mouse");
  await pause(30);
  point("pointerout", "mouse");
  await pause(180);
  expect(rests).toBe(0);

  point("pointerover", "mouse");
  window.dispatchEvent(new Event("scroll"));
  await pause(180);
  expect(rests).toBe(0);
  await pause(220);
  expect(rests).toBe(1);
  await act(async () => root.unmount());
});
