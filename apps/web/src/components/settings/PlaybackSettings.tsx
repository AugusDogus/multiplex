import { ChevronDown } from "lucide-react";
import { type ReactNode, useState } from "react";
import { Storage } from "~/app/storage";
import { Quality } from "~/client/playback";
import {
  type PlaybackPreferences,
  Preferences,
  type SubtitleMode,
} from "~/client/playbackPreferences";
import { Button } from "~/components/ui/button";
import { Menu, MenuCheckboxItem, MenuPopup, MenuTrigger } from "~/components/ui/menu";
import { cn } from "~/lib/utils";

type Choice<A> = { readonly value: A; readonly label: string };

const qualities = Quality.presets.map((quality): Choice<string> => ({
  value: Quality.id(quality),
  label: Quality.label(quality),
}));
const languages: readonly Choice<string | null>[] = [
  { value: null, label: "Set by Plex" },
  ...Preferences.languages.map(({ tag, name }) => ({ value: tag, label: name })),
];
const subtitleModes: readonly Choice<SubtitleMode>[] = [
  { value: "plex", label: "Set by Plex" },
  { value: "always", label: "Always" },
  { value: "foreign", label: "With Foreign Audio" },
  { value: "never", label: "Never" },
];

/** What titles start with in this browser. The same settings, in the same order, as every app. */
export function PlaybackSettings() {
  const [saved, setSaved] = useState(Storage.playback);
  const [autoPlay, setAutoPlay] = useState(Storage.autoPlay);
  function change(next: Partial<PlaybackPreferences>) {
    const preferences = { ...saved, ...next };
    Storage.savePlayback(preferences);
    setSaved(preferences);
  }
  return (
    <>
      <h1 className="text-2xl font-semibold">Playback</h1>
      <div className="bg-card/60 border-border/70 divide-border/70 divide-y rounded-[14px] border">
        <Setting name="Quality at Home" hint="On the same network as your server">
          <Choose
            name="Quality at Home"
            choices={qualities}
            value={saved.qualityAtHome}
            onChange={(qualityAtHome) => change({ qualityAtHome })}
          />
        </Setting>
        <Setting name="Quality Away" hint="Everywhere else">
          <Choose
            name="Quality Away"
            choices={qualities}
            value={saved.qualityAway}
            onChange={(qualityAway) => change({ qualityAway })}
          />
        </Setting>
        <Setting name="Audio Language">
          <Choose
            name="Audio Language"
            choices={languages}
            value={saved.audioLanguage}
            onChange={(audioLanguage) => change({ audioLanguage })}
          />
        </Setting>
        <Setting name="Subtitle Language">
          <Choose
            name="Subtitle Language"
            choices={languages}
            value={saved.subtitleLanguage}
            onChange={(subtitleLanguage) => change({ subtitleLanguage })}
          />
        </Setting>
        <Setting name="Show Subtitles">
          <Choose
            name="Show Subtitles"
            choices={subtitleModes}
            value={saved.showSubtitles}
            onChange={(showSubtitles) => change({ showSubtitles })}
          />
        </Setting>
        <Setting name="Auto Play" hint="Play the next episode when one ends">
          <button
            type="button"
            role="switch"
            aria-label="Auto Play"
            aria-checked={autoPlay}
            onClick={() => {
              Storage.saveAutoPlay(!autoPlay);
              setAutoPlay(!autoPlay);
            }}
            className={cn(
              "focus-visible:ring-ring relative inline-flex h-6 w-10 cursor-pointer items-center rounded-full p-0.5 transition-colors outline-none focus-visible:ring-2 pointer-coarse:after:absolute pointer-coarse:after:-inset-2.5",
              autoPlay ? "bg-primary" : "bg-input",
            )}
          >
            <span
              className={cn(
                "bg-background size-5 rounded-full shadow-sm transition-transform",
                autoPlay && "translate-x-4",
              )}
            />
          </button>
        </Setting>
      </div>
      <p className="text-muted-foreground text-xs text-pretty">
        For this browser only. What you pick in the player is used for that video instead.
      </p>
    </>
  );
}

function Setting(props: {
  readonly name: string;
  readonly hint?: string;
  readonly children: ReactNode;
}) {
  return (
    <div className="flex min-h-14 flex-wrap items-center justify-between gap-x-4 gap-y-2 px-4 py-2.5">
      <div className="min-w-0 flex-1 basis-24">
        {/* As large as the text on the control beside it, at every width. */}
        <p className="text-base font-medium sm:text-sm">{props.name}</p>
        {props.hint === undefined ? null : (
          <p className="text-muted-foreground text-sm text-pretty sm:text-xs">{props.hint}</p>
        )}
      </div>
      <div className="flex shrink-0 items-center">{props.children}</div>
    </div>
  );
}

function Choose<A extends string | null>(props: {
  readonly name: string;
  readonly choices: readonly Choice<A>[];
  readonly value: A;
  readonly onChange: (value: A) => void;
}) {
  const current = props.choices.find(({ value }) => value === props.value) ?? props.choices[0];
  return (
    <Menu>
      <MenuTrigger
        render={
          <Button
            type="button"
            variant="outline"
            size="sm"
            aria-label={`${props.name}: ${current?.label ?? ""}`}
          />
        }
      >
        {current?.label}
        <ChevronDown aria-hidden="true" />
      </MenuTrigger>
      <MenuPopup align="end" className="max-h-[60vh]">
        {props.choices.map(({ value, label }) => (
          <MenuCheckboxItem
            key={label}
            checked={value === current?.value}
            closeOnClick
            onClick={() => props.onChange(value)}
          >
            {label}
          </MenuCheckboxItem>
        ))}
      </MenuPopup>
    </Menu>
  );
}
