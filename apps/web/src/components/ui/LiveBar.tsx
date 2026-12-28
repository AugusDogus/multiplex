/** How far along the program on a channel is. Without a guide only `label` is known. */
export type LiveProgress = {
  /** `Live`, or how far behind a paused channel is. */
  readonly label: string;
  readonly fraction?: number;
  readonly left?: string;
};

/** What a channel has on, drawn where a video has its seek bar. */
export function LiveBar({ program }: { readonly program: LiveProgress | undefined }) {
  return (
    <div className="flex items-center gap-3">
      <span className="inline-flex items-center gap-1.5 rounded-full bg-red-600 px-2.5 py-0.5 text-[11px] font-bold tracking-wide text-white uppercase">
        <span className="size-1.5 rounded-full bg-current" aria-hidden="true" />
        {program?.label ?? "Live"}
      </span>
      {program?.fraction === undefined ? null : (
        <div
          className="h-1 min-w-0 flex-1 overflow-hidden rounded-full bg-white/25"
          role="progressbar"
          aria-label="Program progress"
          aria-valuenow={Math.round(program.fraction * 100)}
        >
          <div
            className="h-full rounded-full bg-red-600"
            style={{ width: `${program.fraction * 100}%` }}
          />
        </div>
      )}
      {program?.left === undefined ? null : (
        <span className="font-mono text-xs text-white/80 tabular-nums">−{program.left}</span>
      )}
    </div>
  );
}
