import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import type { WebClient } from "../client/index";
import { KeptImages, ServerImages, useServerImage } from "./serverImages";
import { testPage } from "./testPage";

testPage();

const Poster = (props: { readonly path: string }) => (
  <img src={useServerImage(props.path) ?? "none"} alt={props.path} />
);
const pathOf = (href: string) => new URL(href).searchParams.get("url") ?? "";
const source = () => document.querySelector("img")?.getAttribute("src");
const pause = (ms: number) => new Promise((done) => setTimeout(done, ms));

test("a picture nobody shows any more is given up on its way, and one that came is kept", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const asked: string[] = [];
  const stopped: string[] = [];
  const client = fromPartial<WebClient>({
    image: (_: unknown, href: string) => {
      asked.push(pathOf(href));
      return pathOf(href) === "/here"
        ? Effect.succeed(new Blob(["picture"]))
        : Effect.never.pipe(
            Effect.onInterrupt(() => Effect.sync(() => stopped.push(pathOf(href)))),
          );
    },
  });
  const server = fromPartial<Parameters<typeof ServerImages>[0]["server"]>({
    uri: "https://haus.example:32400",
    machineIdentifier: "haus",
    // It takes none, as the server on the front page.
    accessToken: "",
  });
  const show = async (...paths: readonly string[]) => {
    await act(async () =>
      root.render(
        <KeptImages client={client}>
          <ServerImages client={client} server={server}>
            {paths.map((path) => (
              <Poster key={path} path={path} />
            ))}
          </ServerImages>
        </KeptImages>,
      ),
    );
    await act(async () => pause(10));
  };

  await show("/here", "/slow", "/other");
  await show("/other");
  expect(stopped).toEqual(["/slow"]);
  await show("/here", "/slow");
  // The one that had come is there at once; the other is asked for anew.
  expect(asked).toEqual(["/here", "/slow", "/other", "/slow"]);
  expect(document.querySelector("img")?.getAttribute("src")).toStartWith("blob:");
  await act(async () => root.unmount());
  document.body.replaceChildren();
});

test("a picture that its server names anew stays until the new one is there", async () => {
  const { act } = await import("react");
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.body.appendChild(document.createElement("div")));
  const arrivals = new Map<string, () => void>();
  const client = fromPartial<WebClient>({
    image: (_: unknown, href: string) =>
      Effect.promise(
        () =>
          new Promise<Blob>((done) => {
            arrivals.set(pathOf(href), () => done(new Blob([href])));
          }),
      ),
  });
  const server = fromPartial<Parameters<typeof ServerImages>[0]["server"]>({
    uri: "https://haus.example:32400",
    machineIdentifier: "haus",
    accessToken: "access",
  });
  const show = (path: string) =>
    act(async () => {
      root.render(
        <KeptImages client={client}>
          <ServerImages client={client} server={server}>
            <Poster path={path} />
          </ServerImages>
        </KeptImages>,
      );
      await pause(10);
    });
  const comes = (path: string) =>
    act(async () => {
      arrivals.get(path)?.();
      await pause(10);
    });

  await show("/library/metadata/1/thumb/100");
  expect(source()).toBe("none");
  await comes("/library/metadata/1/thumb/100");
  const first = source();
  expect(first).toStartWith("blob:");
  await show("/library/metadata/1/thumb/200");
  expect(source()).toBe(first);
  await comes("/library/metadata/1/thumb/200");
  expect(source()).toStartWith("blob:");
  expect(source()).not.toBe(first);
  // Another title has nothing of it.
  await show("/library/metadata/2/thumb/200");
  expect(source()).toBe("none");
  await act(async () => root.unmount());
});
