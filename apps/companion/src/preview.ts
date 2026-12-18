import { defineContract, implement } from "@multiplex/capability";
import { Cache, Effect, Option, Schema as S } from "effect";
import { Label, RoomId } from "./fields";

const Preview = S.Struct({ roomId: RoomId, title: Label, roomName: Label, hostName: Label });
const register = defineContract({
  name: "companion.registerPreview",
  description: "Publish room metadata for ten minutes.",
  input: Preview,
  output: S.Struct({ url: S.String }),
  error: S.Never,
});

export const makePreviews = Effect.fn("companion.previews")(function* (
  origin: string,
  webOrigin: string,
) {
  const cache = yield* Cache.make<string, typeof Preview.Type | undefined>({
    capacity: 1024,
    timeToLive: "10 minutes",
    lookup: () => Effect.succeed(undefined),
  });
  const capability = implement(register, (preview) =>
    Cache.set(cache, preview.roomId, preview).pipe(
      Effect.as({ url: origin + "/r/" + preview.roomId }),
    ),
  );
  const unfurl = Effect.fn("companion.unfurl")(function* (roomId: string) {
    const preview = Option.getOrUndefined(yield* Cache.getOption(cache, roomId));
    return {
      title: preview?.title ?? "Watch Together on Multiplex",
      description: preview
        ? `Join ${preview.hostName} in ${preview.roomName} on Multiplex.`
        : "Join this Watch Together room.",
      image: origin + "/watch-together.png",
      deepLink: "multiplex://room/" + roomId,
      webUrl: webOrigin + "/?roomId=" + roomId,
    };
  });
  return { capability, unfurl };
});

interface Card {
  title: string;
  description: string;
  image: string;
  deepLink: string;
  webUrl: string;
}

export function renderRoom(card: Card) {
  const escape = Bun.escapeHTML;
  const title = escape(card.title),
    description = escape(card.description);
  return new Response(
    `<!doctype html>
<html lang="en" data-mpx-tier="tier1">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${title} | Multiplex</title>
<meta property="og:type" content="website">
<meta property="og:title" content="${title}">
<meta property="og:description" content="${description}">
<meta property="og:image" content="${escape(card.image)}">
<meta name="twitter:card" content="summary_large_image">
<link rel="stylesheet" href="/multiplex.css">
<link rel="stylesheet" href="/room.css">
</head>
<body><main>
<p>Multiplex / Watch Together</p>
<h1>${title}</h1>
<p>${description}</p>
<nav><a href="${escape(card.deepLink)}">Open Multiplex</a>
<a href="${escape(card.webUrl)}">Watch in browser</a></nav>
</main></body></html>`,
    {
      headers: {
        "content-type": "text/html; charset=utf-8",
        "content-security-policy":
          "default-src 'none'; style-src 'self'; base-uri 'none'; frame-ancestors 'none'",
        "referrer-policy": "no-referrer",
        "cache-control": "no-store",
      },
    },
  );
}
