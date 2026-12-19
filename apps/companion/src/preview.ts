import { defineContract, implement } from "@multiplex/capability";
import { Cache, Effect, Option, Schema as S } from "effect";
import { brand, logoPath } from "./brand";
import { Label, RoomId } from "./fields";

const Preview = S.Struct({
  roomId: RoomId,
  title: Label,
  roomName: Label,
  hostName: Label,
  participantCount: S.optionalKey(S.Int.check(S.isBetween({ minimum: 1, maximum: 999 }))),
});
const register = defineContract({
  name: "companion.registerPreview",
  description: "Publish room metadata for ten minutes.",
  input: Preview,
  output: S.Struct({ url: S.String }),
  error: S.Never,
});

export interface Card {
  title: string;
  description: string;
  hostName: string | null;
  participantCount: number | null;
  url: string;
  image: string;
  card: string;
  deepLink: string;
  webUrl: string;
}

const watching = (count: number) => `${count} watching`;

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
    const participantCount = preview?.participantCount ?? null;
    const card: Card = {
      title: preview?.title ?? "Watch Together on Multiplex",
      description: preview
        ? `Join ${preview.hostName} in ${preview.roomName} on Multiplex.` +
          (participantCount === null ? "" : ` ${watching(participantCount)}.`)
        : "Join this Watch Together room.",
      hostName: preview?.hostName ?? null,
      participantCount,
      url: origin + "/r/" + roomId,
      image: origin + "/watch-together.png",
      card: origin + "/og/" + roomId + ".svg",
      deepLink: "multiplex://room/" + roomId,
      webUrl: webOrigin + "/?roomId=" + roomId,
    };
    return card;
  });
  return { capability, unfurl };
});

const logo = (attributes: string) =>
  `<svg ${attributes} xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="${logoPath}"/></svg>`;

export function renderRoom(card: Card) {
  const escape = Bun.escapeHTML;
  const title = escape(card.title),
    description = escape(card.description),
    image = escape(card.image);
  return new Response(
    `<!doctype html>
<html lang="en" data-mpx-tier="tier1" data-mpx-theme="dark">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="dark">
<meta name="theme-color" content="${brand.canvas}">
<title>${title} | Multiplex</title>
<meta name="description" content="${description}">
<link rel="canonical" href="${escape(card.url)}">
<meta property="og:type" content="website">
<meta property="og:site_name" content="Multiplex">
<meta property="og:url" content="${escape(card.url)}">
<meta property="og:title" content="${title}">
<meta property="og:description" content="${description}">
<meta property="og:image" content="${image}">
<meta property="og:image:type" content="image/png">
<meta property="og:image:width" content="1200">
<meta property="og:image:height" content="630">
<meta property="og:image:alt" content="Multiplex Watch Together invitation">
<meta property="og:image" content="${escape(card.card)}">
<meta property="og:image:type" content="image/svg+xml">
<meta name="twitter:card" content="summary_large_image">
<meta name="twitter:title" content="${title}">
<meta name="twitter:description" content="${description}">
<meta name="twitter:image" content="${image}">
<link rel="stylesheet" href="/multiplex.css">
<link rel="stylesheet" href="/room.css">
</head>
<body><main>
<header>${logo('class="logo" role="img" aria-label="Multiplex"')}<span>Watch Together</span></header>
<h1>${title}</h1>
<p>${description}</p>
<nav><a href="${escape(card.deepLink)}">Open in Multiplex</a>
<a href="${escape(card.webUrl)}">Watch in browser</a></nav>
</main></body></html>`,
    {
      headers: {
        "content-type": "text/html; charset=utf-8",
        "content-security-policy":
          "default-src 'none'; style-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'",
        "referrer-policy": "no-referrer",
        "x-content-type-options": "nosniff",
        "cache-control": "no-store",
      },
    },
  );
}

// XML 1.0 forbids these code points even when escaped; one would make the whole card unparsable.
const validXml = (char: string) => {
  const code = char.codePointAt(0) ?? 0;
  return code >= 0x20
    ? code !== 0xfffe && code !== 0xffff
    : code === 0x9 || code === 0xa || code === 0xd;
};
const xml = (value: string) => Bun.escapeHTML(Array.from(value).filter(validXml).join(""));
/** Truncate by code point so the cut never splits a surrogate pair. */
function clip(value: string, max: number) {
  const chars = Array.from(value);
  return chars.length <= max ? value : chars.slice(0, max - 1).join("") + "\u2026";
}

/** Greedy word wrap by code point; the last line is clipped when text remains. */
function wrap(value: string, perLine: number, lines: number) {
  const out: Array<string> = [];
  let rest = value.trim();
  while (rest.length > 0 && out.length < lines - 1) {
    const chars = Array.from(rest);
    if (chars.length <= perLine) break;
    const head = chars.slice(0, perLine + 1).join("");
    const cut = head.lastIndexOf(" ");
    const line = cut > 0 ? head.slice(0, cut) : chars.slice(0, perLine).join("");
    out.push(line);
    rest = rest.slice(line.length).trimStart();
  }
  if (rest.length > 0) out.push(clip(rest, perLine));
  return out;
}

const width = 1200,
  height = 630,
  inset = 80;
const round = (value: number) => Math.round(value * 10) / 10;
/** Platforms show cards at roughly a third of native width, so render the tier1 scale at 2x. */
const px = (vh: number) => round(((vh * height) / 100) * 2);

/** A 1200x630 OpenGraph card with every dynamic string XML-escaped. */
export function renderCard(card: Card) {
  const display = px(brand.sizeVh.display),
    title = px(brand.sizeVh.title),
    body = px(brand.sizeVh.body);
  const logoSize = round(display * 1.5);
  const titleLines = wrap(card.title, 24, 2);
  const titleTop = round(height * 0.5);
  const subtitleY = round(titleTop + (titleLines.length - 1) * display * 1.15 + title * 1.6);
  const subtitle =
    card.hostName === null
      ? "Join this Watch Together room."
      : clip("Hosted by " + card.hostName, 40);
  const textFont = `font-family="${xml(brand.fontText)}"`;
  const tspans = titleLines
    .map(
      (line, i) =>
        `<tspan x="${inset}" dy="${i === 0 ? 0 : round(display * 1.15)}">${xml(line)}</tspan>`,
    )
    .join("");
  const count =
    card.participantCount === null
      ? ""
      : `\n<text x="${inset}" y="${height - inset}" fill="${brand.accent}" ${textFont} font-size="${body}">${xml(watching(card.participantCount))}</text>`;
  return new Response(
    `<svg xmlns="http://www.w3.org/2000/svg" width="${width}" height="${height}" viewBox="0 0 ${width} ${height}" role="img" aria-label="${xml(card.title)}">
<rect width="${width}" height="${height}" fill="${brand.canvas}"/>
<g transform="translate(${inset} ${inset}) scale(${round(logoSize / 24)})" fill="none" stroke="${brand.accent}" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="${logoPath}"/></g>
<text x="${round(inset * 1.5 + logoSize)}" y="${round(inset + logoSize * 0.66)}" fill="${brand.accent}" ${textFont} font-size="${title}">Multiplex · Watch Together</text>
<text x="${inset}" y="${titleTop}" fill="${brand.text}" font-family="${xml(brand.fontDisplay)}" font-size="${display}" font-weight="700">${tspans}</text>
<text x="${inset}" y="${subtitleY}" fill="${brand.text}" fill-opacity="${brand.secondaryOpacity}" ${textFont} font-size="${title}">${xml(subtitle)}</text>${count}
</svg>
`,
    {
      headers: {
        "content-type": "image/svg+xml; charset=utf-8",
        "content-security-policy": "default-src 'none'",
        "x-content-type-options": "nosniff",
        "cache-control": "no-store",
      },
    },
  );
}
