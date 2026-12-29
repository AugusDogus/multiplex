/** Something that went wrong, as the viewer reads it, and what a developer would ask about it. */
export type Problem = {
  /** Plain words: what happened, what is still fine, what to do. */
  readonly text: string;
  /** What to head it with, where there is room for a heading. */
  readonly title?: string;
  /** The request, status or cause. Shown only when asked for. */
  readonly details?: string;
};

/** What every client error has. `detail` is there when `message` leaves something technical out. */
export type Described = { readonly message: string; readonly detail?: string };

export const Problem = {
  say: (text: string): Problem => ({ text }),

  /** `error` in its own words, after what could not be done and before what is still true. */
  of: (
    error: Described,
    around: { readonly before?: string; readonly after?: string } = {},
  ): Problem => ({
    text: [around.before, error.message, around.after]
      .filter((part) => part !== undefined)
      .join(" "),
    ...(error.detail === undefined ? {} : { details: error.detail }),
  }),

  /** Several at once, such as every part of a page that is missing. */
  all: (problems: readonly Problem[]): Problem | undefined => {
    if (problems.length === 0) return undefined;
    const details = problems.flatMap((problem) => problem.details ?? []);
    return {
      text: problems.map((problem) => problem.text).join(" "),
      ...(details.length === 0 ? {} : { details: details.join("\n") }),
    };
  },
} as const;
