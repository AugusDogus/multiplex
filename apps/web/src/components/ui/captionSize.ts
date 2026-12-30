/** How large subtitles are drawn. The sizes are version 1's, and grow with a player over 900 px high. */
export type CaptionSize = keyof typeof sizes;

const sizes = {
  small: {
    label: "Small",
    line: "px-2.5 py-0.5 text-[length:max(var(--text-sm),1.55cqh)]",
    cue: "[&::cue]:text-[length:max(var(--text-sm),1.55cqh)]",
  },
  medium: {
    label: "Medium",
    line: "px-3 py-1 text-[length:max(var(--text-lg),2cqh)]",
    cue: "[&::cue]:text-[length:max(var(--text-lg),2cqh)]",
  },
  large: {
    label: "Large",
    line: "px-3 py-1 text-[length:max(var(--text-xl),2.2cqh)]",
    cue: "[&::cue]:text-[length:max(var(--text-xl),2.2cqh)]",
  },
  "extra-large": {
    label: "Extra Large",
    line: "px-4 py-1.5 text-[length:max(var(--text-2xl),2.65cqh)]",
    cue: "[&::cue]:text-[length:max(var(--text-2xl),2.65cqh)]",
  },
} as const;

const all: readonly CaptionSize[] = ["small", "medium", "large", "extra-large"];

export const CaptionSize = {
  standard: "medium",
  choices: all.map((id) => ({ id, label: sizes[id].label })),
  parse: (value: string | null): CaptionSize | undefined => all.find((size) => size === value),
  /** For a line that Multiplex draws. */
  line: (size: CaptionSize) => sizes[size].line,
  /** For a video whose cues the browser draws. */
  cue: (size: CaptionSize) => sizes[size].cue,
} as const;
