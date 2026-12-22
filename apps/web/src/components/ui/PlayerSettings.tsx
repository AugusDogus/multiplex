import { useState } from "react";
import { cn } from "~/lib/utils";
import { PlayerIcon } from "./PlayerIcon";

type SettingsChoice = { readonly id: string; readonly label: string };

/** One picker in the player settings popover, e.g. audio tracks or quality. */
export type SettingsGroup = {
  readonly id: string;
  readonly label: string;
  readonly choices: readonly SettingsChoice[];
  readonly selected: string;
  readonly onSelect: (id: string) => void;
};

/** The group a tab strip opens on: the remembered one while it still exists, else the first. */
export function activeGroup(groups: readonly SettingsGroup[], remembered: string | undefined) {
  return groups.find((g) => g.id === remembered) ?? groups[0];
}

/**
 * Settings popover above the transport. A compact segmented tab strip (Audio, Subtitles,
 * Quality, Speed) always stays in view; only the open tab's radio list scrolls, inside a
 * height bound that keeps the popover clear of the scrubber. Groups with fewer than two
 * choices are omitted, since there is nothing to pick. It scales from the gear's center, 3.5rem
 * in from the popover's right edge.
 */
export function PlayerSettings(props: { readonly groups: readonly SettingsGroup[] }) {
  const groups = props.groups.filter((g) => g.choices.length > 1);
  const [remembered, setRemembered] = useState<string | undefined>(undefined);
  const active = activeGroup(groups, remembered);
  return (
    <div
      className="animate-in fade-in-0 zoom-in-95 absolute right-4 bottom-[calc(100%-0.5rem)] z-20 grid max-h-[min(22rem,65vh)] w-72 origin-[calc(100%-3.5rem)_100%] grid-rows-[auto_minmax(0,1fr)] overflow-hidden rounded-xl border border-white/15 bg-black/85 text-white shadow-2xl backdrop-blur-xl duration-150 md:right-6"
      role="dialog"
      aria-label="Playback settings"
    >
      {active === undefined ? (
        <p className="p-4 text-sm text-white/70">No other tracks or qualities for this item.</p>
      ) : (
        <>
          {groups.length > 1 ? (
            <div
              className="flex items-center gap-1 border-b border-white/10 p-1.5"
              role="tablist"
              aria-label="Setting"
            >
              {groups.map((group) => (
                <button
                  key={group.id}
                  type="button"
                  role="tab"
                  id={`mpx-settings-tab-${group.id}`}
                  className={cn(
                    "flex-1 cursor-pointer rounded-lg px-2.5 py-1.5 text-xs font-medium transition-colors",
                    group.id === active.id
                      ? "bg-white/15 text-white"
                      : "text-white/65 hover:bg-white/10 hover:text-white",
                  )}
                  aria-selected={group.id === active.id}
                  aria-controls={`mpx-settings-${group.id}`}
                  onClick={() => setRemembered(group.id)}
                >
                  {group.label}
                </button>
              ))}
            </div>
          ) : (
            <h3
              className="border-b border-white/10 px-3.5 py-2.5 text-xs font-semibold tracking-wide text-white/70 uppercase"
              id={`mpx-settings-tab-${active.id}`}
            >
              {active.label}
            </h3>
          )}
          <div
            className="overflow-y-auto p-1.5"
            id={`mpx-settings-${active.id}`}
            role={groups.length > 1 ? "tabpanel" : undefined}
            aria-labelledby={`mpx-settings-tab-${active.id}`}
          >
            <div
              className="flex flex-col gap-0.5"
              role="radiogroup"
              aria-labelledby={`mpx-settings-tab-${active.id}`}
            >
              {active.choices.map((choice) => {
                const selected = choice.id === active.selected;
                return (
                  <button
                    key={choice.id}
                    type="button"
                    role="radio"
                    className={cn(
                      "flex w-full cursor-pointer items-center justify-between gap-2 rounded-lg px-3 py-2 text-left text-sm transition-colors hover:bg-white/10",
                      selected ? "font-medium text-white" : "text-white/70 hover:text-white",
                    )}
                    aria-checked={selected}
                    onClick={() => active.onSelect(choice.id)}
                  >
                    {choice.label}
                    <span
                      className={cn(
                        "mpx-settings__check shrink-0 transition-opacity",
                        selected ? "opacity-100" : "opacity-0",
                      )}
                      aria-hidden="true"
                    >
                      <PlayerIcon name="check" small />
                    </span>
                  </button>
                );
              })}
            </div>
          </div>
        </>
      )}
    </div>
  );
}
