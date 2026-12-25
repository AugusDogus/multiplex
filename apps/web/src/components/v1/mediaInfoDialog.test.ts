import { expect, test } from "bun:test";
import { Effect } from "effect";
import { ClientIdentity, Endpoints } from "~/client/config";
import { createWebClient } from "~/client/index";
import type { MediaItem } from "~/client/library";
import { loadMediaInfo } from "./MediaInfoDialog";

test("Get Info on a list entry without streams reads the whole item from the server", async () => {
  // A Plex list names each item's parts but not their streams.
  const listed: MediaItem = {
    ratingKey: "9",
    key: "/library/metadata/9",
    type: "movie",
    title: "Heat",
    Media: [{ Part: [{ key: "/library/parts/9/file.mkv" }] }],
  };
  const pms = Bun.serve({
    port: 0,
    fetch: (request) =>
      new URL(request.url).pathname === "/library/metadata/9"
        ? Response.json({
            MediaContainer: {
              Metadata: [
                {
                  ...listed,
                  Media: [
                    {
                      Part: [
                        { key: "/library/parts/9/file.mkv", Stream: [{ id: 1, streamType: 1 }] },
                      ],
                    },
                  ],
                },
              ],
            },
          })
        : new Response("no", { status: 404 }),
  });
  const client = createWebClient({
    endpoints: Endpoints.emulator(pms.url.origin),
    identity: ClientIdentity.make("media-info"),
  });
  const server = {
    name: "Local",
    machineIdentifier: "local",
    uri: pms.url.origin,
    accessToken: "token",
    local: true,
    relay: false,
  };
  const info = await Effect.runPromise(
    Effect.result(loadMediaInfo(client, server, listed)),
  ).finally(() => pms.stop(true));
  expect(info).toMatchObject({
    _tag: "Success",
    success: { Media: [{ Part: [{ Stream: [{ id: 1, streamType: 1 }] }] }] },
  });
});
