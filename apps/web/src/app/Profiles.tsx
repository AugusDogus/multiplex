/** The profiles of a Plex Home, to switch to another one. */
import { Check, Lock } from "lucide-react";
import { type FormEvent, useState } from "react";
import { Avatar as PlexAvatar, Home as HomeProfile, type HomeUser } from "../client/home";
import type { Problem } from "../client/problem";
import { Avatar, AvatarFallback, AvatarImage } from "../components/ui/avatar";
import { Button } from "../components/ui/button";
import {
  Dialog,
  DialogHeader,
  DialogPanel,
  DialogPopup,
  DialogTitle,
} from "../components/ui/dialog";
import { Input } from "../components/ui/input";
import { ProblemText } from "../components/ui/problem";
import { Spinner } from "./Loading";

const bringIntoView = (element: HTMLElement | null) => element?.scrollIntoView({ block: "center" });

type Switching =
  | { readonly kind: "Idle" }
  | { readonly kind: "Prompt"; readonly user: HomeUser; readonly error: Problem | null }
  | { readonly kind: "Switching"; readonly user: HomeUser };

/** Resolves to why the switch was refused, if it was. */
export type SwitchProfile = (user: HomeUser, pin?: string) => Promise<Problem | undefined>;

/** Switches at once, or asks for the PIN first. */
export function useProfileSwitch(onSwitch: SwitchProfile) {
  const [state, setState] = useState<Switching>({ kind: "Idle" });
  async function go(user: HomeUser, pin?: string) {
    setState({ kind: "Switching", user });
    const error = await onSwitch(user, pin);
    setState(error === undefined ? { kind: "Idle" } : { kind: "Prompt", user, error });
  }
  return {
    state,
    choose: (user: HomeUser) => {
      if (user.protected) setState({ kind: "Prompt", user, error: null });
      else void go(user);
    },
    submit: (pin: string) => {
      if (state.kind === "Prompt") void go(state.user, state.user.protected ? pin : undefined);
    },
    cancel: () => setState({ kind: "Idle" }),
  };
}
export type ProfileSwitch = ReturnType<typeof useProfileSwitch>;

function PinForm(props: { readonly switching: ProfileSwitch }) {
  const { state, submit, cancel } = props.switching;
  const [pin, setPin] = useState("");
  if (state.kind !== "Prompt") return null;
  return (
    <form
      // It can open below what shows of a long list.
      ref={bringIntoView}
      onSubmit={(event: FormEvent) => {
        event.preventDefault();
        submit(pin);
      }}
      className="bg-card/60 flex flex-wrap items-center gap-2 rounded-xl border p-3"
    >
      <Lock className="text-muted-foreground size-4" />
      <span className="text-sm font-medium">
        {HomeProfile.label(state.user)}
        {state.user.protected ? " PIN" : null}
      </span>
      {state.user.protected ? (
        <Input
          type="password"
          inputMode="numeric"
          value={pin}
          onChange={(e) => setPin(e.target.value)}
          placeholder="4-digit PIN"
          autoFocus
          className="w-36"
          required
        />
      ) : null}
      <Button type="submit" size="sm">
        Switch
      </Button>
      <Button type="button" variant="ghost" size="sm" onClick={cancel}>
        Cancel
      </Button>
      {state.error ? <ProblemText problem={state.error} className="w-full" /> : null}
    </form>
  );
}

export function ProfileFace({ user }: { readonly user: HomeUser }) {
  const picture = PlexAvatar.httpsOnly(user.thumb);
  const name = HomeProfile.label(user);
  return (
    <Avatar className="size-6">
      {picture === undefined ? null : <AvatarImage src={picture} alt="" />}
      <AvatarFallback className="text-foreground text-xs">
        {name.slice(0, 1).toUpperCase()}
      </AvatarFallback>
    </Avatar>
  );
}

/** Every profile as a row of the account drawer, and the PIN under the one that asks for it. */
export function ProfileRows(props: {
  readonly users: readonly HomeUser[];
  readonly currentId: number | undefined;
  readonly className: string;
  readonly onSwitch: SwitchProfile;
}) {
  const switching = useProfileSwitch(props.onSwitch);
  const { state } = switching;
  return props.users.map((user) => {
    const isCurrent = user.id === props.currentId;
    const isChosen = state.kind !== "Idle" && state.user.id === user.id;
    return (
      <li key={user.id}>
        <button
          type="button"
          aria-current={isCurrent ? "true" : undefined}
          disabled={state.kind === "Switching"}
          onClick={() => isCurrent || switching.choose(user)}
          className={props.className}
        >
          <ProfileFace user={user} />
          <span className="min-w-0 flex-1 truncate">{HomeProfile.label(user)}</span>
          {isChosen && state.kind === "Switching" ? (
            <Spinner label={`Switching to ${HomeProfile.label(user)}`} />
          ) : isCurrent ? (
            <Check aria-hidden="true" className="size-4 shrink-0" />
          ) : user.protected ? (
            <>
              <Lock aria-hidden="true" className="text-muted-foreground size-4 shrink-0" />
              <span className="sr-only">Asks for a PIN</span>
            </>
          ) : null}
        </button>
        {isChosen && state.kind === "Prompt" ? (
          <div className="px-3 pb-3">
            <PinForm switching={switching} />
          </div>
        ) : null}
      </li>
    );
  });
}

/** The PIN in a dialog, for a menu that has closed by then. */
export function PinDialog(props: { readonly switching: ProfileSwitch }) {
  const { state, cancel } = props.switching;
  return (
    <Dialog
      open={state.kind === "Prompt"}
      onOpenChange={(open) => {
        if (!open) cancel();
      }}
    >
      <DialogPopup className="max-w-lg">
        <DialogHeader>
          <DialogTitle>Switch Profile</DialogTitle>
        </DialogHeader>
        <DialogPanel>
          <PinForm switching={props.switching} />
        </DialogPanel>
      </DialogPopup>
    </Dialog>
  );
}
