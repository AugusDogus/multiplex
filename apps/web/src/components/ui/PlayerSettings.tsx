import { Check, ChevronLeft, ChevronRight, LoaderCircle } from "lucide-react";
import { Fragment, useEffect, useRef, useState } from "react";
import { cn } from "~/lib/utils";

type SettingsChoice = { readonly id: string; readonly label: string };

/** One picker in the player settings menu, e.g. audio tracks or quality. */
export type SettingsGroup = {
  readonly id: string;
  readonly label: string;
  readonly choices: readonly SettingsChoice[];
  readonly selected: string;
  /** What the selected choice costs, when it is worth knowing. */
  readonly note?: string | undefined;
  /**
   * A promise says when the choice has taken effect, and takes the menu back to its first list.
   * Without one the choices stay on screen.
   */
  readonly onSelect: (id: string) => Promise<void> | void;
};

/** A setting that is only on or off, e.g. Auto Play. */
export type SettingsToggle = {
  readonly label: string;
  readonly on: boolean;
  readonly onChange: (on: boolean) => void;
};

const rowClass =
  "flex w-full cursor-pointer items-center gap-3 rounded-md px-3 py-2 text-left text-sm transition-colors hover:bg-white/10 focus-visible:bg-white/10 focus-visible:outline-none";

/**
 * Settings above the transport: one row per setting with its current value, each opening its
 * choices in place. A setting with a single choice only shows its value.
 */
export function PlayerSettings(props: {
  readonly groups: readonly SettingsGroup[];
  readonly toggles?: readonly SettingsToggle[];
  /** Where it opens, when that is not above the film's controls. */
  readonly className?: string;
  /** The setting to open on; the list of settings when absent. */
  readonly initial?: string;
}) {
  const { groups, toggles = [] } = props;
  const [opened, setOpened] = useState(props.initial);
  const pane = groups.find((group) => group.id === opened);
  /** The choice that is on its way. Nothing else can be picked meanwhile. */
  const [pending, setPending] = useState<string>();
  const isOpen = useRef(true);
  useEffect(() => {
    isOpen.current = true;
    return () => {
      isOpen.current = false;
    };
  }, []);

  async function pick(group: SettingsGroup, id: string) {
    if (pending !== undefined) return;
    const effect = group.onSelect(id);
    if (effect === undefined) return;
    setPending(id);
    await effect;
    if (!isOpen.current) return;
    setPending(undefined);
    setOpened(undefined);
  }
  return (
    <div
      data-player-panel=""
      className={cn(
        "animate-in fade-in-0 zoom-in-95 absolute right-4 bottom-[calc(100%-0.5rem)] z-20 max-h-[min(22rem,65cqh)] w-80 max-w-[calc(100%-2rem)] origin-[calc(100%-3.5rem)_100%] overflow-y-auto rounded-xl border border-white/15 bg-black/85 p-1.5 text-white shadow-2xl backdrop-blur-xl duration-150 md:right-6",
        props.className,
      )}
      role="dialog"
      aria-label="Playback settings"
    >
      {pane === undefined ? (
        <>
          {groups.map((group) => (
            <Fragment key={group.id}>
              <SettingRow group={group} onOpen={() => setOpened(group.id)} />
              <SettingNote group={group} />
            </Fragment>
          ))}
          {groups.length > 0 && toggles.length > 0 ? (
            <div className="my-1 h-px bg-white/10" />
          ) : null}
          {toggles.map((toggle) => (
            <button
              key={toggle.label}
              type="button"
              role="switch"
              aria-checked={toggle.on}
              onClick={() => toggle.onChange(!toggle.on)}
              className={rowClass}
            >
              {toggle.label}
              <span
                className={cn(
                  "ml-auto inline-flex h-5 w-9 items-center rounded-full p-0.5 transition-colors",
                  toggle.on ? "bg-white" : "bg-white/25",
                )}
              >
                <span
                  className={cn(
                    "size-4 rounded-full transition-transform",
                    toggle.on ? "translate-x-4 bg-black" : "bg-white",
                  )}
                />
              </span>
            </button>
          ))}
        </>
      ) : (
        <>
          <button
            type="button"
            aria-label={`Back from ${pane.label}`}
            onClick={() => setOpened(undefined)}
            className={cn(rowClass, "gap-2 px-2 font-medium")}
          >
            <ChevronLeft className="size-4 text-white/60" aria-hidden="true" />
            {pane.label}
          </button>
          <SettingNote group={pane} />
          <div className="my-1 h-px bg-white/10" />
          <div role="radiogroup" aria-label={pane.label}>
            {pane.choices.map((choice) => {
              const selected = choice.id === pane.selected;
              return (
                <button
                  key={choice.id}
                  type="button"
                  role="radio"
                  aria-checked={selected}
                  aria-disabled={pending !== undefined}
                  onClick={() => void pick(pane, choice.id)}
                  className={cn(
                    rowClass,
                    "aria-disabled:cursor-default aria-disabled:opacity-50 aria-disabled:hover:bg-transparent",
                  )}
                >
                  {choice.id === pending ? (
                    <LoaderCircle className="size-4 shrink-0 animate-spin" aria-label="Changing" />
                  ) : (
                    <Check
                      className={cn("size-4 shrink-0", !selected && "invisible")}
                      aria-hidden="true"
                    />
                  )}
                  {choice.label}
                </button>
              );
            })}
          </div>
        </>
      )}
    </div>
  );
}

function SettingNote({ group }: { readonly group: SettingsGroup }) {
  return group.note === undefined ? null : (
    <p className="px-3 pb-2 text-xs text-pretty text-white/60">{group.note}</p>
  );
}

function SettingRow(props: { readonly group: SettingsGroup; readonly onOpen: () => void }) {
  const { group } = props;
  const value = group.choices.find((choice) => choice.id === group.selected)?.label ?? "None";
  const content = (
    <>
      <span className="shrink-0">{group.label}</span>
      <span className="ml-auto min-w-0 truncate text-xs text-white/60">{value}</span>
    </>
  );
  return group.choices.length > 1 ? (
    <button type="button" onClick={props.onOpen} className={rowClass}>
      {content}
      <ChevronRight className="size-4 shrink-0 text-white/60" aria-hidden="true" />
    </button>
  ) : (
    <div className="flex items-center gap-3 px-3 py-2 text-sm">{content}</div>
  );
}
