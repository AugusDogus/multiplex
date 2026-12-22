import { cn } from "~/lib/utils";

interface MediaProgressBarProps {
  /** Playback progress as a percentage (0-100). */
  readonly value: number;
  readonly className?: string;
  readonly fillClassName?: string;
}

export function MediaProgressBar({ value, className, fillClassName }: MediaProgressBarProps) {
  return (
    <div className={className}>
      <div
        className={cn("h-full", fillClassName)}
        style={{ width: `${Math.min(Math.max(value, 0), 100)}%` }}
      />
    </div>
  );
}
