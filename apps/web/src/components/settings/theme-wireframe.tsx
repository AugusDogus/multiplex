// The frame and its split panes are adapted from T3 Code, MIT. See public/licenses/t3-code/NOTICE.
import { cn } from "~/lib/utils";
import type { ThemeCardPreviewColors } from "./theme-preview-colors";

/** How strongly each poster of a shelf takes the theme's accent, so a row looks like films. */
const posterTints = [30, 62, 18, 44, 26] as const;
/** The poster in focus: one the System card's split does not hide on either side. */
const focused = 1;

/** One shelf of posters: its title, then a row that runs off the right edge. */
function Shelf(props: {
  readonly colors: ThemeCardPreviewColors;
  readonly line: string;
  readonly top: string;
  /** Tints start here, so no two shelves show the same row. */
  readonly from: number;
  readonly focus?: boolean;
}) {
  const { colors, line } = props;
  return (
    <span className="absolute right-0 left-[27%]" style={{ top: props.top }}>
      <span
        className="block h-1 w-1/3 rounded-full sm:h-1.5"
        style={{ backgroundColor: colors.text, opacity: 0.55 }}
      />
      <span className="mt-1.5 flex gap-[4%] sm:mt-2.5">
        {posterTints.map((_, index) => {
          const tint = posterTints[(index + props.from) % posterTints.length] ?? 0;
          const inFocus = props.focus === true && index === focused;
          return (
            <span key={index} className="block w-[19%] shrink-0">
              <span
                className="block aspect-2/3 w-full rounded-[3px] sm:rounded-[5px]"
                style={{
                  backgroundImage: `linear-gradient(to bottom, color-mix(in oklab, ${colors.accent} ${tint}%, ${colors.surface}), color-mix(in oklab, ${colors.accent} ${tint / 3}%, ${colors.surface}))`,
                  boxShadow: inFocus
                    ? `0 0 0 1px ${colors.canvas}, 0 0 0 2.5px ${colors.accent}`
                    : `inset 0 0 0 1px ${line}`,
                }}
              />
              <span
                className="mt-1 block h-0.5 rounded-full sm:mt-1.5 sm:h-1"
                style={{
                  width: inFocus ? "90%" : "65%",
                  backgroundColor: inFocus ? colors.text : line,
                }}
              />
            </span>
          );
        })}
      </span>
    </span>
  );
}

/** A miniature of Home: the sidebar, then shelves of posters with one title in focus. */
function ThemeWireframePane({
  colors,
  clip,
}: {
  colors: ThemeCardPreviewColors;
  clip?: "left" | "right" | undefined;
}) {
  const line = `color-mix(in oklab, ${colors.text} 16%, transparent)`;
  return (
    <span
      className="absolute inset-0"
      style={
        clip === undefined
          ? undefined
          : {
              clipPath:
                clip === "left"
                  ? "polygon(0 0, calc(50% - 1px) 0, calc(50% - 1px) 100%, 0 100%)"
                  : "polygon(calc(50% + 1px) 0, 100% 0, 100% 100%, calc(50% + 1px) 100%)",
            }
      }
    >
      <span className="absolute inset-0" style={{ backgroundColor: colors.canvas }} />

      {/* Sidebar: the page that is open, two libraries, then the account */}
      <span
        className="absolute inset-y-0 left-0 flex w-[22%] flex-col gap-[4%] p-[3%]"
        style={{ backgroundColor: colors.sidebar, boxShadow: `inset -1px 0 0 ${line}` }}
      >
        {["75%", "60%", "85%"].map((width, index) => (
          <span
            key={width}
            className="flex h-[11%] w-full items-center gap-[12%] rounded-[3px] px-[10%] sm:rounded-[5px]"
            style={index === 0 ? { backgroundColor: colors.accentSurface } : undefined}
          >
            <span
              className="block aspect-square w-[14%] shrink-0 rounded-[1px] sm:rounded-[2px]"
              style={{ backgroundColor: colors.text, opacity: index === 0 ? 0.8 : 0.35 }}
            />
            <span className="block min-w-0 flex-1">
              <span
                className="block h-0.5 rounded-full sm:h-1"
                style={{ width, backgroundColor: colors.text, opacity: index === 0 ? 0.8 : 0.35 }}
              />
            </span>
          </span>
        ))}
        <span className="mt-auto flex w-full items-center gap-[12%] px-[10%]">
          <span
            className="block aspect-square w-[22%] shrink-0 rounded-full"
            style={{ backgroundColor: colors.accent }}
          />
          <span
            className="block h-0.5 w-1/2 rounded-full sm:h-1"
            style={{ backgroundColor: line }}
          />
        </span>
      </span>

      <Shelf colors={colors} line={line} top="9%" from={0} focus />
      <Shelf colors={colors} line={line} top="72%" from={2} />
    </span>
  );
}

export function ThemeWireframe({
  className,
  panes,
}: {
  /** Sizing (height) for the frame; the pane geometry is percentage based. */
  className?: string;
  panes: ReadonlyArray<{
    colors: ThemeCardPreviewColors;
    clip?: "left" | "right";
  }>;
}) {
  return (
    <span
      aria-hidden
      className={cn(
        "border-border/60 relative block w-full overflow-hidden rounded-[10px] border",
        className,
      )}
    >
      {panes.map((pane) => (
        <ThemeWireframePane clip={pane.clip} colors={pane.colors} key={pane.clip ?? "pane"} />
      ))}
    </span>
  );
}
