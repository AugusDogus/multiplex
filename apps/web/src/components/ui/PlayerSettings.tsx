export type SettingsChoice = { readonly id: string; readonly label: string };

/** One picker in the player settings popover, e.g. audio tracks or quality. */
export type SettingsGroup = {
  readonly id: string;
  readonly label: string;
  readonly choices: readonly SettingsChoice[];
  readonly selected: string;
  readonly onSelect: (id: string) => void;
};

/**
 * v1-style settings popover above the gear button: each group is a radio list. Groups with
 * fewer than two choices are omitted, since there is nothing to pick.
 */
export function PlayerSettings(props: { readonly groups: readonly SettingsGroup[] }) {
  const groups = props.groups.filter((g) => g.choices.length > 1);
  return (
    <div className="mpx-settings" role="dialog" aria-label="Playback settings">
      {groups.length === 0 ? (
        <p className="mpx-settings__empty">No other tracks or qualities for this item.</p>
      ) : null}
      {groups.map((group) => (
        <section key={group.id} className="mpx-settings__group">
          <h3 className="mpx-settings__label" id={`mpx-settings-${group.id}`}>
            {group.label}
          </h3>
          <div role="radiogroup" aria-labelledby={`mpx-settings-${group.id}`}>
            {group.choices.map((choice) => (
              <button
                key={choice.id}
                type="button"
                role="radio"
                className="mpx-settings__choice"
                aria-checked={choice.id === group.selected}
                onClick={() => group.onSelect(choice.id)}
              >
                {choice.label}
              </button>
            ))}
          </div>
        </section>
      ))}
    </div>
  );
}
