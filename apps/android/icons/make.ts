/**
 * Draws every Android and Apple icon from `mark.svg` and `wordmark.svg`, in the colors of the
 * Multiplex tokens. To change the logo, replace `mark.svg` (one path in a square viewport) and run
 * `bun apps/android/icons/make.ts`. The PNGs for Apple need `rsvg-convert`, from librsvg.
 */
import { mkdir } from "node:fs/promises";
import { dirname, join } from "node:path";
import tokens from "../../../spec/tokens/multiplex.tokens.json";

const HERE = import.meta.dir;
const RES = join(HERE, "../app/src/main/res");
const APPLE = join(HERE, "../../apple");

const CANVAS = tokens.color.dark.canvas.$value.hex;
const INK = tokens.color.dark.text.primary.$value.hex;
const LIGHT_CANVAS = tokens.color.light.canvas.$value.hex;
const LIGHT_INK = tokens.color.light.text.primary.$value.hex;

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

/** The height of the name's capitals when it is `width` wide. Its box also reaches below the baseline, for the p. */
const capitals = (width: number) => ((104.55 - wordmark.box[1]) * width) / wordmark.box[2];

function banner(): string {
  const left = (BANNER.width - BANNER.mark - BANNER.gap - BANNER.word) / 2;
  return [
    `    <path
        android:fillColor="${CANVAS}"
        android:pathData="M0 0h${BANNER.width}v${BANNER.height}H0z" />`,
    placed(mark, left, (BANNER.height - BANNER.mark) / 2, BANNER.mark),
    placed(
      wordmark,
      left + BANNER.mark + BANNER.gap,
      (BANNER.height - capitals(BANNER.word)) / 2,
      BANNER.word,
    ),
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

// Apple

/** `svg` as an SVG element in `ink`, scaled to `width`, its top left corner at `left`, `top`. */
function element(svg: Svg, left: number, top: number, width: number, ink: string): string {
  const [x, y, boxWidth] = svg.box;
  const scale = width / boxWidth;
  const paint =
    svg.stroke === undefined
      ? `fill="${ink}"`
      : `fill="none" stroke="${ink}" stroke-width="${svg.stroke}" stroke-linecap="round" stroke-linejoin="round"`;
  return `<path transform="translate(${number(left - x * scale)} ${number(top - y * scale)}) scale(${number(scale)})" d="${svg.path}" ${paint}/>`;
}

type Picture = { width: number; height: number; canvas?: string; body?: string };

async function png(path: string, picture: Picture, scale = 1): Promise<void> {
  const { width, height, canvas, body = "" } = picture;
  const background =
    canvas === undefined ? "" : `<rect width="${width}" height="${height}" fill="${canvas}"/>`;
  const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${width} ${height}">${background}${body}</svg>`;
  const target = join(APPLE, path);
  await mkdir(dirname(target), { recursive: true });
  const size = ["-w", String(width * scale), "-h", String(height * scale)];
  const drawn = Bun.spawnSync(["rsvg-convert", ...size, "-o", target], { stdin: Buffer.from(svg) });
  if (!drawn.success)
    throw new Error(`rsvg-convert could not draw ${path}: ${drawn.stderr.toString()}`);
}

const INFO = { author: "xcode", version: 1 };
const contents = (folder: string, value: object) =>
  Bun.write(
    join(APPLE, folder, "Contents.json"),
    `${JSON.stringify({ ...value, info: INFO }, null, 2)}\n`,
  );

const centered = (width: number, height: number, size: number, ink: string) =>
  element(mark, (width - size) / 2, (height - size) / 2, size, ink);

/** The iPhone and iPad icon. The system lays its own dark or tinted background under the last two. */
async function appIcon(): Promise<void> {
  const folder = "Apps/MultiplexiOS/Assets.xcassets/AppIcon.appiconset";
  const side = 1024;
  const looks = [
    { name: "light", canvas: LIGHT_CANVAS, ink: LIGHT_INK },
    { name: "dark", ink: INK },
    { name: "tinted", ink: INK },
  ];
  await Promise.all(
    looks.map(({ name, ink, ...rest }) =>
      png(`${folder}/${name}.png`, {
        width: side,
        height: side,
        body: centered(side, side, side * 0.62, ink),
        ...rest,
      }),
    ),
  );
  await contents(folder, {
    images: looks.map(({ name }) => ({
      ...(name === "light" ? {} : { appearances: [{ appearance: "luminosity", value: name }] }),
      filename: `${name}.png`,
      idiom: "universal",
      platform: "ios",
      size: `${side}x${side}`,
    })),
  });
  await contents("Apps/MultiplexiOS/Assets.xcassets", {});
}

const TV = "Apps/MultiplexTV/Assets.xcassets";
const BRAND = `${TV}/App Icon & Top Shelf Image.brandassets`;

async function tvImages(
  folder: string,
  picture: Picture,
  scales: readonly number[],
): Promise<void> {
  await Promise.all(scales.map((scale) => png(`${folder}/${scale}x.png`, picture, scale)));
  await contents(folder, {
    images: scales.map((scale) => ({ filename: `${scale}x.png`, idiom: "tv", scale: `${scale}x` })),
  });
}

/** Apple TV tilts the layers apart under the finger: the mark floats over the canvas. */
async function tvStack(
  name: string,
  width: number,
  height: number,
  scales: readonly number[],
): Promise<void> {
  const layers: Record<string, Picture> = {
    Front: { width, height, body: centered(width, height, height * 0.6, INK) },
    Back: { width, height, canvas: CANVAS },
  };
  await Promise.all(
    Object.entries(layers).map(async ([layer, picture]) => {
      const folder = `${BRAND}/${name}.imagestack/${layer}.imagestacklayer`;
      await tvImages(`${folder}/Content.imageset`, picture, scales);
      await contents(folder, {});
    }),
  );
  await contents(`${BRAND}/${name}.imagestack`, {
    layers: Object.keys(layers).map((layer) => ({ filename: `${layer}.imagestacklayer` })),
  });
}

/** Shown over the row of apps while Multiplex is focused in it: the mark beside the name. */
function topShelf(width: number, height: number): Picture {
  const scale = (height * 0.9) / BANNER.height;
  const word = BANNER.word * scale;
  const side = BANNER.mark * scale;
  const left = (width - side - BANNER.gap * scale - word) / 2;
  const body =
    element(mark, left, (height - side) / 2, side, INK) +
    element(wordmark, left + side + BANNER.gap * scale, (height - capitals(word)) / 2, word, INK);
  return { width, height, canvas: CANVAS, body };
}

async function tvIcon(): Promise<void> {
  const names = {
    small: "App Icon",
    large: "App Icon - App Store",
    shelf: "Top Shelf Image",
    wide: "Top Shelf Image Wide",
  };
  await Promise.all([
    tvStack(names.small, 400, 240, [1, 2]),
    tvStack(names.large, 1280, 768, [1]),
    tvImages(`${BRAND}/${names.shelf}.imageset`, topShelf(1920, 720), [1, 2]),
    tvImages(`${BRAND}/${names.wide}.imageset`, topShelf(2320, 720), [1, 2]),
  ]);
  await contents(BRAND, {
    assets: [
      {
        filename: `${names.small}.imagestack`,
        idiom: "tv",
        role: "primary-app-icon",
        size: "400x240",
      },
      {
        filename: `${names.large}.imagestack`,
        idiom: "tv",
        role: "primary-app-icon",
        size: "1280x768",
      },
      {
        filename: `${names.shelf}.imageset`,
        idiom: "tv",
        role: "top-shelf-image",
        size: "1920x720",
      },
      {
        filename: `${names.wide}.imageset`,
        idiom: "tv",
        role: "top-shelf-image-wide",
        size: "2320x720",
      },
    ],
  });
  await contents(TV, {});
}

type Point = readonly [x: number, y: number];

/** An SVG arc as cubic curves of at most a quarter turn each (SVG 1.1, appendix F.6). */
function arc(
  from: Point,
  radii: Point,
  tilt: number,
  large: boolean,
  sweep: boolean,
  to: Point,
): Point[][] {
  const [cos, sin] = [Math.cos((tilt * Math.PI) / 180), Math.sin((tilt * Math.PI) / 180)];
  const [dx, dy] = [(from[0] - to[0]) / 2, (from[1] - to[1]) / 2];
  const [px, py] = [cos * dx + sin * dy, cos * dy - sin * dx];
  const grow = Math.max(1, Math.hypot(px / radii[0], py / radii[1]));
  const [rx, ry] = [radii[0] * grow, radii[1] * grow];
  const spread = (rx * py) ** 2 + (ry * px) ** 2;
  const reach =
    Math.sqrt(Math.max(0, (rx * ry) ** 2 - spread) / spread) * (large === sweep ? -1 : 1);
  const [cx, cy] = [(reach * rx * py) / ry, (-reach * ry * px) / rx];
  const start = Math.atan2((py - cy) / ry, (px - cx) / rx);
  let turn = Math.atan2((-py - cy) / ry, (-px - cx) / rx) - start;
  if (sweep && turn < 0) turn += 2 * Math.PI;
  if (!sweep && turn > 0) turn -= 2 * Math.PI;
  const pieces = Math.max(1, Math.ceil(Math.abs(turn) / (Math.PI / 2) - 1e-9));
  const step = turn / pieces;
  const pull = (4 / 3) * Math.tan(step / 4);
  const at = (x: number, y: number): Point => [
    cos * (cx + rx * x) - sin * (cy + ry * y) + (from[0] + to[0]) / 2,
    sin * (cx + rx * x) + cos * (cy + ry * y) + (from[1] + to[1]) / 2,
  ];
  return Array.from({ length: pieces }, (_, index) => {
    const [a, b] = [start + index * step, start + (index + 1) * step];
    return [
      at(Math.cos(a) - pull * Math.sin(a), Math.sin(a) + pull * Math.cos(a)),
      at(Math.cos(b) + pull * Math.sin(b), Math.sin(b) - pull * Math.cos(b)),
      at(Math.cos(b), Math.sin(b)),
    ];
  });
}

/** How many numbers each path command takes. The smooth and quadratic curves are not among them. */
const COMMANDS = new Map([
  ["M", 2],
  ["L", 2],
  ["H", 1],
  ["V", 1],
  ["C", 6],
  ["A", 7],
  ["Z", 0],
]);

/** The path as the lines of a SwiftUI `Path`. */
function swiftPath(path: string): string[] {
  const lines: string[] = [];
  let here: Point = [0, 0];
  let first: Point = [0, 0];
  const p = ([x, y]: Point) => `p(${number(x)}, ${number(y)})`;
  const curve = ([one, two, end]: Point[]) => {
    if (one === undefined || two === undefined || end === undefined) return;
    lines.push(`path.addCurve(to: ${p(end)}, control1: ${p(one)}, control2: ${p(two)})`);
    here = end;
  };
  const line = (to: Point) => {
    lines.push(`path.addLine(to: ${p(to)})`);
    here = to;
  };
  for (const [, letter = "", rest = ""] of path.matchAll(/([a-zA-Z])([^a-zA-Z]*)/g)) {
    const values = (rest.match(/-?(?:\d+\.?\d*|\.\d+)/g) ?? []).map(Number);
    const kind = letter.toUpperCase();
    const count = COMMANDS.get(kind);
    if (count === undefined)
      throw new Error(
        `mark.svg uses the path command ${letter}, which make.ts cannot draw for Apple.`,
      );
    if (kind === "Z") {
      lines.push("path.closeSubpath()");
      here = first;
    }
    const starts =
      count === 0
        ? []
        : Array.from({ length: Math.floor(values.length / count) }, (_, turn) => turn * count);
    for (const index of starts) {
      const [x, y]: Point = letter === kind ? [0, 0] : here;
      const value = (offset: number) => values[index + offset] ?? 0;
      const point = (offset: number): Point => [x + value(offset), y + value(offset + 1)];
      if (kind === "M" && index === 0) {
        here = point(0);
        first = here;
        lines.push(`path.move(to: ${p(here)})`);
      } else if (kind === "M" || kind === "L") line(point(0));
      else if (kind === "H") line([x + value(0), here[1]]);
      else if (kind === "V") line([here[0], y + value(0)]);
      else if (kind === "C") curve([point(0), point(2), point(4)]);
      else
        arc(here, [value(0), value(1)], value(2), value(3) === 1, value(4) === 1, point(5)).forEach(
          curve,
        );
    }
  }
  return lines;
}

const [markX, markY, markSide] = mark.box;
const swift = `#if os(iOS) || os(tvOS)
import SwiftUI

// Drawn by apps/android/icons/make.ts. Do not edit.

/// The Multiplex mark, fitted and centered in \`rect\`.
public struct MultiplexMark: Shape {
    /// The side of the square the mark is drawn in; the stroke is measured in the same units.
    static let side: CGFloat = ${number(markSide)}
    /// \`nil\` for a mark that is filled rather than stroked.
    static let strokeWidth: CGFloat? = ${mark.stroke ?? "nil"}

    public init() {}

    public func path(in rect: CGRect) -> Path {
        let unit = min(rect.width, rect.height) / Self.side
        func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint {
            CGPoint(x: rect.midX + (x - ${number(markX + markSide / 2)}) * unit, y: rect.midY + (y - ${number(markY + markSide / 2)}) * unit)
        }
        var path = Path()
${swiftPath(mark.path)
  .map((line) => `        ${line}`)
  .join("\n")}
        return path
    }
}
#endif
`;

const shape = join(APPLE, "Sources/MultiplexDesign/Primitives/MultiplexMark.swift");
await Promise.all([appIcon(), tvIcon(), Bun.write(shape, swift)]);
console.log("Drew the Android and Apple icons.");
