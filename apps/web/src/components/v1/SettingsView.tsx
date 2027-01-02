import { Check, ExternalLink, Plus, Server } from "lucide-react";
import { type ReactNode, useState } from "react";
import { InAppLink } from "~/app/inAppLink";
import { ProfileRows } from "~/app/Profiles";
import { Route, type SettingsPage, settingsPages } from "~/app/router";
import { AddThemeDialog } from "~/components/settings/AddThemeDialog";
import { PlaybackSettings } from "~/components/settings/PlaybackSettings";
import { AppearanceModes, ThemeLibrary } from "~/components/settings/ThemeLibrary";
import { Button } from "~/components/ui/button";
import {
  Dialog,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogPopup,
  DialogTitle,
} from "~/components/ui/dialog";
import { ThemePreferences } from "~/lib/themes/theme-preferences";
import { ThemeStore, useThemePreferences } from "~/lib/themes/theme-store";
import { type ResolvedTheme, useTheme } from "~/lib/themes/use-theme";
import type { VsCodeTheme } from "~/lib/themes/vscode-theme";
import { cn } from "~/lib/utils";
import { Account, type AccountLink } from "./account";
import type { AccountActions } from "./AccountDrawer";

export interface SettingsViewProps {
  readonly page: SettingsPage;
  readonly onOpenPage: (page: SettingsPage) => void;
  readonly account: Omit<AccountActions, "userName" | "onSignOut">;
}

type OpenDialog =
  | { readonly kind: "None" }
  | { readonly kind: "Add" }
  | { readonly kind: "Reset" }
  | { readonly kind: "Remove"; readonly theme: VsCodeTheme };

/** One page of Settings. Wide windows list them in the sidebar, phones above the page. */
export function SettingsView(props: SettingsViewProps) {
  return (
    <div className="mx-auto flex w-full max-w-4xl flex-col gap-6 px-4 py-6 pb-24 md:px-8 lg:py-8">
      <nav aria-label="Settings" className="bg-muted flex flex-wrap gap-1 rounded-lg p-1 md:hidden">
        {settingsPages.map(({ page, title }) => (
          <a
            key={page}
            href={Route.format({ kind: "Settings", page })}
            aria-current={props.page === page ? "page" : undefined}
            onClick={(event) => InAppLink.follow(event, () => props.onOpenPage(page))}
            className="text-muted-foreground aria-[current=page]:bg-background aria-[current=page]:text-foreground focus-visible:ring-ring flex min-h-9 flex-1 items-center justify-center rounded-md px-2 text-sm font-medium outline-none focus-visible:ring-2 aria-[current=page]:shadow-sm"
          >
            {title}
          </a>
        ))}
      </nav>
      {props.page === "playback" ? (
        <PlaybackSettings />
      ) : props.page === "account" ? (
        <AccountSettings {...props.account} />
      ) : (
        <Appearance />
      )}
    </div>
  );
}

/** Who is watching and from which server, then what Plex keeps of the account on its own pages. */
function AccountSettings(props: SettingsViewProps["account"]) {
  const { session, server, servers, homeUsers } = props;
  const email = session?.user.email;
  return (
    <>
      <h1 className="text-2xl font-semibold">Account</h1>
      {homeUsers.length > 1 ? (
        <Group title="Profile">
          <ul className="grid gap-2 sm:grid-cols-2">
            <ProfileRows
              users={homeUsers}
              currentId={session?.user.id}
              className={choiceClass}
              onSwitch={props.onSwitchProfile}
            />
          </ul>
        </Group>
      ) : null}
      {servers.length > 1 ? (
        <Group title="Server">
          <ul className="grid gap-2 sm:grid-cols-2">
            {servers.map((entry) => {
              const isCurrent = entry.machineIdentifier === server?.machineIdentifier;
              return (
                <li key={entry.machineIdentifier}>
                  <button
                    type="button"
                    aria-current={isCurrent ? "true" : undefined}
                    onClick={() => props.onSwitchServer(entry.machineIdentifier)}
                    className={choiceClass}
                  >
                    <Server className="text-muted-foreground size-4 shrink-0" />
                    <span className="min-w-0 flex-1 truncate">{entry.name}</span>
                    {isCurrent ? <Check className="size-4 shrink-0" /> : null}
                  </button>
                </li>
              );
            })}
          </ul>
        </Group>
      ) : null}
      <Group title="Plex">
        <div className={cardClass}>
          {email ? (
            <div className={cn(cardRow, "justify-between")}>
              <span className="font-medium">E-mail</span>
              <span className="text-muted-foreground min-w-0 truncate">{email}</span>
            </div>
          ) : null}
          {Account.links(session?.user).map((link) => (
            <LinkRow key={link.href} {...link} />
          ))}
        </div>
      </Group>
      <Group title="Multiplex">
        <div className={cardClass}>
          <LinkRow label="About Multiplex" href="/about" />
        </div>
      </Group>
    </>
  );
}

const choiceClass =
  "bg-card/60 hover:bg-accent/20 focus-visible:ring-ring border-border/70 aria-[current=true]:border-ring flex min-h-11 w-full cursor-pointer items-center gap-2.5 rounded-[14px] border px-3 py-2 text-left text-sm outline-none focus-visible:ring-2 aria-[current=true]:font-medium";
const cardClass =
  "bg-card/60 border-border/70 divide-border/70 divide-y overflow-hidden rounded-[14px] border text-base sm:text-sm";
const cardRow = "flex min-h-14 items-center gap-3 px-4 py-2.5";

/** A page outside the app, which opens beside it. */
function LinkRow({ label, href }: AccountLink) {
  return (
    <a
      href={href}
      target="_blank"
      rel="noopener noreferrer"
      className={cn(
        cardRow,
        "hover:bg-accent/40 focus-visible:ring-ring font-medium outline-none focus-visible:ring-2 focus-visible:ring-inset",
      )}
    >
      <span className="min-w-0 flex-1 truncate">{label}</span>
      <ExternalLink aria-hidden="true" className="text-muted-foreground size-4 shrink-0" />
    </a>
  );
}

/** Colors, for this browser. */
function Appearance() {
  const { theme, setTheme } = useTheme();
  const snapshot = useThemePreferences();
  const [dialog, setDialog] = useState<OpenDialog>({ kind: "None" });
  const [error, setError] = useState<string | null>(null);
  const preferences = snapshot.status === "ready" ? snapshot.value : ThemePreferences.empty;
  const disabled = snapshot.status !== "ready";

  function save(update: (current: ThemePreferences) => ThemePreferences) {
    const saved = ThemeStore.update((current) => ({ ok: true, value: update(current) }));
    setError(saved.ok ? null : saved.error);
  }
  const choose = (appearance: ResolvedTheme, id: string | null) =>
    save((current) => ThemePreferences.select(current, appearance, id));
  const close = () => setDialog({ kind: "None" });

  return (
    <>
      <h1 className="text-2xl font-semibold">Appearance</h1>
      <Group title="Color scheme">
        <AppearanceModes
          mode={theme}
          preferences={preferences}
          disabled={disabled}
          onChange={setTheme}
        />
      </Group>
      <Group
        title="Themes"
        action={
          <Button
            type="button"
            variant="outline"
            size="sm"
            disabled={disabled}
            onClick={() => setDialog({ kind: "Add" })}
          >
            <Plus className="size-3.5" />
            Add theme
          </Button>
        }
      >
        <ThemeLibrary
          preferences={preferences}
          disabled={disabled}
          onChoose={choose}
          onRemove={(removed) => setDialog({ kind: "Remove", theme: removed })}
        />
        <p className="text-muted-foreground text-xs">
          Choose a light and dark palette independently. System follows your device.
        </p>
      </Group>
      {error === null ? null : (
        <p role="alert" className="text-destructive text-sm">
          {error}
        </p>
      )}
      {snapshot.status === "error" ? (
        <div className="flex flex-col items-start gap-2">
          <p role="alert" className="text-destructive text-sm">
            {snapshot.error}
          </p>
          <Button type="button" variant="outline" onClick={() => setDialog({ kind: "Reset" })}>
            Reset saved themes
          </Button>
        </div>
      ) : null}

      {dialog.kind === "Add" ? <AddThemeDialog onClose={close} /> : null}
      {dialog.kind === "Remove" ? (
        <Confirm
          title={`Remove ${dialog.theme.name}?`}
          text="Multiplex will use its default palette instead. You can import this theme again later. Your files are unchanged."
          action="Remove theme"
          onConfirm={() => save((current) => ThemePreferences.remove(current, dialog.theme.id))}
          onClose={close}
        />
      ) : null}
      {dialog.kind === "Reset" ? (
        <Confirm
          title="Reset saved themes?"
          text="This removes every theme you added to this browser, and Multiplex uses its default palettes again. Your files are unchanged."
          action="Reset themes"
          onConfirm={() => {
            const reset = ThemeStore.reset();
            setError(reset.ok ? null : reset.error);
          }}
          onClose={close}
        />
      ) : null}
    </>
  );
}

/** Asks once more before something is gone. */
function Confirm(props: {
  readonly title: string;
  readonly text: string;
  readonly action: string;
  readonly onConfirm: () => void;
  readonly onClose: () => void;
}) {
  return (
    <Dialog
      open
      onOpenChange={(open) => {
        if (!open) props.onClose();
      }}
    >
      <DialogPopup className="sm:max-w-lg">
        <DialogHeader>
          <DialogTitle>{props.title}</DialogTitle>
          <DialogDescription>{props.text}</DialogDescription>
        </DialogHeader>
        <DialogFooter>
          <Button type="button" variant="outline" onClick={props.onClose}>
            Cancel
          </Button>
          <Button
            type="button"
            onClick={() => {
              props.onConfirm();
              props.onClose();
            }}
          >
            {props.action}
          </Button>
        </DialogFooter>
      </DialogPopup>
    </Dialog>
  );
}

function Group(props: {
  readonly title: string;
  readonly action?: ReactNode;
  readonly children: ReactNode;
}) {
  return (
    <section className="flex flex-col gap-3" aria-label={props.title}>
      <div className="flex min-h-8 items-center justify-between gap-3">
        <h2 className="text-muted-foreground text-base font-medium sm:text-sm">{props.title}</h2>
        {props.action}
      </div>
      {props.children}
    </section>
  );
}
