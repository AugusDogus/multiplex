import { expect, test } from "bun:test";
import { testPage } from "../../app/testPage";
import { type Flow, useTrouble } from "./playerTrouble";
import type { Interruption } from "./streamLoss";

testPage();

const pause = (ms: number) => new Promise((done) => setTimeout(done, ms));

test("that the server is gone is said once nothing is left to play, and not before", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const flows: Flow[] = [];
  const said: { now?: ReturnType<typeof useTrouble>["trouble"] } = {};
  function Player(props: { readonly isStuck: boolean; readonly kind: Interruption["kind"] }) {
    const interruption = { kind: props.kind, problem: { text: "Cannot reach Haus." } };
    const playback = { isStuck: props.isStuck, ended: false, failure: null, interruption };
    said.now = useTrouble(playback, (flow) => void flows.push(flow)).trouble;
    return null;
  }
  const draw = async (isStuck: boolean, kind: Interruption["kind"], ms: number) => {
    await act(async () => root.render(<Player isStuck={isStuck} kind={kind} />));
    await act(async () => pause(ms));
    return said.now;
  };
  // It plays on from what is loaded.
  expect(await draw(false, "Waiting", 1_100)).toBeNull();
  expect(await draw(true, "Waiting", 1_100)).toEqual({
    problem: { text: "Cannot reach Haus." },
    hasStopped: false,
  });
  expect(await draw(true, "GaveUp", 0)).toMatchObject({ hasStopped: true });
  expect(await draw(false, "GaveUp", 0)).toBeNull();
  expect(flows).toEqual(["Playing", "Waiting", "Stopped", "Playing"]);
  await act(async () => root.unmount());
});
