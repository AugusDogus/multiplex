import { Command } from "lucide-react";
import { useState } from "react";
import { Button } from "~/components/ui/button";
import type { Problem } from "~/client/problem";
import { Input } from "~/components/ui/input";
import { PlexTerms, SignInWithPlex } from "./SignIn";

export interface LoginFormProps {
  readonly defaultEmulatorOrigin: string;
  readonly showEmulator: boolean;
  readonly error?: Problem | undefined;
  readonly signingIn?: boolean;
  readonly onPlexSignIn: () => void;
  readonly onEmulatorConnect: (origin: string) => void;
}

export function LoginForm({
  defaultEmulatorOrigin,
  showEmulator,
  error,
  signingIn = false,
  onPlexSignIn,
  onEmulatorConnect,
}: LoginFormProps) {
  const [origin, setOrigin] = useState(defaultEmulatorOrigin);

  return (
    <div
      data-screen="connect"
      className="bg-background flex min-h-svh flex-col items-center justify-center gap-6 p-6 md:p-10"
    >
      <div className="flex w-full max-w-sm flex-col gap-4">
        <div className="frost shadow-glass flex flex-col gap-6 rounded-2xl border bg-(--glass-card) p-6 sm:p-8">
          <div className="flex flex-col gap-6">
            <div className="flex flex-col items-center gap-2">
              <div className="flex flex-col items-center gap-2 font-medium">
                <div className="bg-primary/10 text-primary mb-2 flex size-12 items-center justify-center rounded-xl">
                  <Command className="size-6" />
                </div>
                <span className="sr-only">Multiplex</span>
              </div>
              <h1 className="text-xl font-bold tracking-tight">Welcome to Multiplex</h1>
              <div className="text-muted-foreground text-center text-sm text-balance">
                Sign in with your Plex account to continue
              </div>
            </div>

            <SignInWithPlex error={error} signingIn={signingIn} onSignIn={onPlexSignIn} />
          </div>

          <PlexTerms className="text-center" />
        </div>

        <nav
          aria-label="About Multiplex"
          className="text-muted-foreground flex justify-center gap-6 text-xs"
        >
          <a href="/about" className="hover:text-foreground underline-offset-4 hover:underline">
            What is Multiplex?
          </a>
          <a href="/privacy" className="hover:text-foreground underline-offset-4 hover:underline">
            Privacy
          </a>
        </nav>

        {showEmulator ? (
          <form
            data-emulator-form=""
            className="frost shadow-glass flex flex-col gap-3 rounded-2xl border bg-(--glass-card) p-6 sm:p-8"
            onSubmit={(event) => {
              event.preventDefault();
              onEmulatorConnect(origin.trim());
            }}
          >
            <div className="flex flex-col gap-1">
              <span className="text-muted-foreground text-[11px] font-semibold tracking-wider uppercase">
                Developer
              </span>
              <h2 className="text-sm font-semibold">Connect to Local Emulator</h2>
            </div>
            <label className="flex flex-col gap-1.5 text-xs">
              <span className="text-muted-foreground">Emulator origin</span>
              <Input
                type="url"
                value={origin}
                onChange={(event) => setOrigin(event.target.value)}
                required
              />
            </label>
            <Button type="submit" variant="secondary" className="w-full">
              Connect
            </Button>
          </form>
        ) : null}
      </div>
    </div>
  );
}
