import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { Trouble, unplayable } from "./playerTrouble";

const says = (code: number, hasOpened: boolean, media: "video" | "audio" = "video") =>
  unplayable({ code, message: "" }, hasOpened, media).problem.text;
const card = (onRetry: Parameters<typeof Trouble>[0]["onRetry"]) =>
  renderToStaticMarkup(
    <Trouble
      problem={{ text: "Playback stopped." }}
      hasStopped
      onRetry={onRetry}
      onFailed={() => {}}
    />,
  );

test("the player blames the file only when nothing of the title has played", () => {
  expect(says(4, false)).toStartWith("This browser cannot play this file.");
  expect(says(4, true)).toContain("the server no longer answers");
  expect(says(2, false)).toContain("the server no longer answers");
  // Music has no other quality to try.
  expect(says(4, false, "audio")).not.toContain("quality");
  // It came, and it was broken.
  expect(says(3, true)).toStartWith("This browser cannot play this file.");
});

test("the player offers to try again when it can", () => {
  expect(card(() => Promise.resolve(undefined))).toContain("Try Again");
  expect(card(undefined)).not.toContain("Try Again");
});
