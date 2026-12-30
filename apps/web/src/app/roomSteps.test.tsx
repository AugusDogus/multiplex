import { beforeEach, expect, test } from "bun:test";
import { Route } from "./router";
import { useRoomSteps } from "./roomSteps";
import { testPage } from "./testPage";

const page = testPage();
const noop = () => {};
const steps: { readonly state: unknown; readonly url: string }[] = [];
let index = 0;

/** A history that moves at once, as the one of the test page has no steps to go back to. */
beforeEach(() => {
  steps.splice(0, steps.length, { state: Route.state(1), url: "/room/r1" });
  index = 0;
});
const history = {
  get state() {
    return steps[index]?.state;
  },
  pushState: (state: unknown, _: string, url: string) => {
    index += 1;
    steps.splice(index, steps.length, { state, url });
  },
  replaceState: (state: unknown, _: string, url: string) => {
    steps[index] = { state, url };
  },
  go: (by: number) => {
    index += by;
    window.dispatchEvent(new Event("popstate"));
  },
  back: () => history.go(-1),
};
const shown = () => Route.roomStep(history.state);

/** A room page: whether its player shows, and what was asked of it. */
async function room(isShown: boolean) {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  Object.defineProperty(page, "history", { value: history, configurable: true });
  Object.defineProperty(page, "location", {
    get: () => new URL(steps[index]?.url ?? "/", "http://127.0.0.1"),
    configurable: true,
  });
  const asked: string[] = [];
  let closed = noop;
  function Page(props: { readonly isShown: boolean }) {
    closed = useRoomSteps({
      roomId: "r1",
      isShown: props.isShown,
      onBack: () => asked.push("Back"),
      onForward: () => asked.push("Forward"),
    });
    return null;
  }
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const show = (next: boolean) => act(() => root.render(<Page isShown={next} />));
  await show(isShown);
  return { asked, show, closed: () => closed(), leave: () => act(() => root.unmount()) };
}

test("the player gets a step above the lobby, which Back and Close both lead to", async () => {
  const { asked, show, closed, leave } = await room(false);
  expect(steps).toHaveLength(1);
  await show(true);
  expect(steps).toHaveLength(2);
  expect(shown()).toBe("Player");

  history.back();
  expect(asked).toEqual(["Back"]);
  expect(shown()).toBe("Lobby");
  await show(false);

  // Join, and Close: that is not to be closed a second time.
  await show(true);
  expect(steps).toHaveLength(2);
  await show(false);
  closed();
  expect(asked).toEqual(["Back"]);
  expect(index).toBe(0);
  expect(shown()).toBe("Lobby");

  history.go(1);
  expect(asked).toEqual(["Back", "Forward"]);
  await leave();
});

test("a player reloaded on its step does not get a second one", async () => {
  steps.push({ state: Route.state(2, "Player"), url: "/room/r1" });
  index = 1;
  const { asked, leave } = await room(true);
  expect(steps).toHaveLength(2);
  history.back();
  expect(asked).toEqual(["Back"]);
  await leave();
});

test("a room that went on to another title keeps its lobby under its player", async () => {
  const { show, leave } = await room(false);
  await show(true);
  history.replaceState(Route.state(2, "Player"), "", "/room/r2");
  await leave();
  const next = await room(true);
  expect(steps).toHaveLength(2);
  history.back();
  expect(steps[0]).toMatchObject({ state: { mpxDepth: 1, mpxRoom: "Lobby" } });
  expect(steps[0]?.url).toEndWith("/room/r2");
  await next.leave();
});
