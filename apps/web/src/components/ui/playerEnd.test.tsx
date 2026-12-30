import { expect, test } from "bun:test";
import { testPage } from "../../app/testPage";
import { Transport } from "./Transport";

testPage();
const noop = () => {};

test("a room's player says how far it is off, but not once the title has ended", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  Object.defineProperty(document, "fullscreenElement", { value: null, configurable: true });
  const host = document.body.appendChild(document.createElement("div"));
  const root = createRoot(host);
  await act(() =>
    root.render(
      <Transport
        intent={undefined}
        title="Orbit 1"
        startAtSeconds={0}
        autoplay={false}
        drift={{ kind: "Seeking", driftMs: 10_500 }}
        onSeek={noop}
        onPlayPause={noop}
        onClose={noop}
      />,
    ),
  );
  expect(host.textContent).toContain("Resyncing 10.5s");
  await act(() => host.querySelector("video")?.dispatchEvent(new Event("ended")));
  expect(host.textContent).not.toContain("Resyncing");
  await act(() => root.unmount());
});
