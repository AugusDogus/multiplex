/**
 * Draws every app icon from `mark.svg` and `wordmark.svg`, in the colors of the Multiplex tokens.
 * To change the logo, replace `mark.svg` (strokes in a square viewport) and run `bun apps/android/icons/make.ts`.
 */
import { join } from "node:path";
import tokens from "../../../spec/tokens/multiplex.tokens.json";

const HERE = import.meta.dir;
const RES = join(HERE, "../app/src/main/res");

const CANVAS = tokens.color.dark.canvas.$value.hex;
const INK = tokens.color.dark.text.primary.$value.hex;

type Svg = {
  path: string;
  box: readonly [x: number, y: number, width: number, height: number];
  stroke: string | undefined;
};

async function read(name: string): Promise<Svg> {
  const text = await Bun.file(join(HERE, name)).text();
  const attribute = (key: string) => text.match(new RegExp(`\\s${key}="([^"]+)"`))?.[1];
  const path = attribute("d");
  const [x, y, width, height] = (attribute("viewBox") ?? "").split(" ").map(Number);
  if (
    path === undefined ||
    x === undefined ||
    y === undefined ||
    width === undefined ||
    height === undefined
  ) {
    throw new Error(`${name} needs a viewBox and one path. Nothing was drawn.`);
  }
  return { path, box: [x, y, width, height], stroke: attribute("stroke-width") };
}

const mark = await read("mark.svg");
const wordmark = await read("wordmark.svg");

const number = (value: number) => String(Number(value.toFixed(3)));

const NOTE = "<!-- Drawn by apps/android/icons/make.ts. Do not edit. -->";

function vector(width: number, height: number, body: string): string {
  return `<?xml version="1.0" encoding="utf-8"?>
${NOTE}
<vector xmlns:android="http://schemas.android.com/apk/res/android"
    android:width="${width}dp"
    android:height="${height}dp"
    android:viewportWidth="${width}"
    android:viewportHeight="${height}">
${body}
</vector>
`;
}

/** `svg` scaled to `width`, its top left corner at `left`, `top`. */
function placed(svg: Svg, left: number, top: number, width: number): string {
  const [x, y, boxWidth] = svg.box;
  const scale = width / boxWidth;
  const paint =
    svg.stroke === undefined
      ? [`android:fillColor="${INK}"`]
      : [
          `android:strokeColor="${INK}"`,
          'android:strokeLineCap="round"',
          'android:strokeLineJoin="round"',
          `android:strokeWidth="${svg.stroke}"`,
        ];
  return `    <group
        android:scaleX="${number(scale)}"
        android:scaleY="${number(scale)}"
        android:translateX="${number(left - x * scale)}"
        android:translateY="${number(top - y * scale)}">
        <path
            android:pathData="${svg.path}"
${paint.map((line) => `            ${line}`).join("\n")} />
    </group>`;
}

/** Launchers cut a 108dp square down to its middle 72dp or less; 48dp keeps the mark clear of every shape. */
const LAUNCHER = 108;
const LAUNCHER_MARK = 48;

/** The television banner: the mark beside the name, as one centered block. */
const BANNER = { width: 320, height: 180, mark: 44, gap: 17, word: 157.5 };

function banner(): string {
  const left = (BANNER.width - BANNER.mark - BANNER.gap - BANNER.word) / 2;
  const wordHeight = (BANNER.word * wordmark.box[3]) / wordmark.box[2];
  // The name's box reaches below its baseline for the p; its capitals line up with the middle of the mark.
  const capitals = (wordHeight * (104.55 - wordmark.box[1])) / wordmark.box[3];
  return [
    `    <path
        android:fillColor="${CANVAS}"
        android:pathData="M0 0h${BANNER.width}v${BANNER.height}H0z" />`,
    placed(mark, left, (BANNER.height - BANNER.mark) / 2, BANNER.mark),
    placed(wordmark, left + BANNER.mark + BANNER.gap, (BANNER.height - capitals) / 2, BANNER.word),
  ].join("\n");
}

const inset = (LAUNCHER - LAUNCHER_MARK) / 2;
const files = {
  "drawable/ic_mark.xml": vector(mark.box[2], mark.box[3], placed(mark, 0, 0, mark.box[2])),
  "drawable/ic_launcher_foreground.xml": vector(
    LAUNCHER,
    LAUNCHER,
    placed(mark, inset, inset, LAUNCHER_MARK),
  ),
  "drawable/tv_banner.xml": vector(BANNER.width, BANNER.height, banner()),
  "mipmap-anydpi/ic_launcher.xml": `<?xml version="1.0" encoding="utf-8"?>
${NOTE}
<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@color/launcher_background" />
    <foreground android:drawable="@drawable/ic_launcher_foreground" />
    <monochrome android:drawable="@drawable/ic_launcher_foreground" />
</adaptive-icon>
`,
  "values/colors.xml": `<?xml version="1.0" encoding="utf-8"?>
${NOTE}
<resources>
    <color name="launcher_background">${CANVAS}</color>
</resources>
`,
};

await Promise.all(Object.entries(files).map(([name, text]) => Bun.write(join(RES, name), text)));
console.log(`Drew ${Object.keys(files).length} Android files.`);
