import { useState } from "react";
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
 * choices are omitted, since there is nothing to pick.
 */
export function PlayerSettings(props: { readonly groups: readonly SettingsGroup[] }) {
  const groups = props.groups.filter((g) => g.choices.length > 1);
  const [remembered, setRemembered] = useState<string | undefined>(undefined);
  const active = activeGroup(groups, remembered);
  return (
    <div className="mpx-settings" role="dialog" aria-label="Playback settings">
      {active === undefined ? (
        <p className="mpx-settings__empty">No other tracks or qualities for this item.</p>
      ) : (
        <>
          {groups.length > 1 ? (
            <div className="mpx-settings__tabs" role="tablist" aria-label="Setting">
              {groups.map((group) => (
                <button
                  key={group.id}
                  type="button"
                  role="tab"
                  id={`mpx-settings-tab-${group.id}`}
                  className="mpx-settings__tab"
                  aria-selected={group.id === active.id}
                  aria-controls={`mpx-settings-${group.id}`}
                  onClick={() => setRemembered(group.id)}
                >
                  {group.label}
                </button>
              ))}
            </div>
          ) : (
            <h3 className="mpx-settings__label" id={`mpx-settings-tab-${active.id}`}>
              {active.label}
            </h3>
          )}
          <div
            className="mpx-settings__panel"
            id={`mpx-settings-${active.id}`}
            role={groups.length > 1 ? "tabpanel" : undefined}
            aria-labelledby={`mpx-settings-tab-${active.id}`}
          >
            <div role="radiogroup" aria-labelledby={`mpx-settings-tab-${active.id}`}>
              {active.choices.map((choice) => (
                <button
                  key={choice.id}
                  type="button"
                  role="radio"
                  className="mpx-settings__choice"
                  aria-checked={choice.id === active.selected}
                  onClick={() => active.onSelect(choice.id)}
                >
                  {choice.label}
                  <span className="mpx-settings__check" aria-hidden="true">
                    <PlayerIcon name="check" small />
                  </span>
                </button>
              ))}
            </div>
          </div>
        </>
      )}
    </div>
  );
}
