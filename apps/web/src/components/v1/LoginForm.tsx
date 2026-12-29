import { CircleAlert, Command } from "lucide-react";
import { useState } from "react";
import { Button } from "~/components/ui/button";
import type { Problem } from "~/client/problem";
import { Input } from "~/components/ui/input";
import { ProblemDetails } from "~/components/ui/problem";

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

            <div className="flex flex-col gap-4">
              {error ? (
                <div
                  className="border-destructive/24 bg-destructive/8 flex items-start gap-3 rounded-lg border p-3 text-sm"
                  role="alert"
                >
                  <CircleAlert
                    aria-hidden="true"
                    className="text-destructive mt-0.5 size-4 shrink-0"
                  />
                  <div>
                    <p className="font-medium">{error.title ?? "Couldn’t connect to Plex"}</p>
                    <p className="text-muted-foreground mt-0.5 text-xs leading-5 text-pretty">
                      {error.text}
                    </p>
                    <ProblemDetails problem={error} />
                  </div>
                </div>
              ) : null}

              <Button
                type="button"
                onClick={onPlexSignIn}
                loading={signingIn}
                className="w-full"
                size="lg"
              >
                <svg
                  xmlns="http://www.w3.org/2000/svg"
                  viewBox="0 0 24 24"
                  className="size-4"
                  fill="currentColor"
                  aria-hidden="true"
                >
                  <path d="M11.643 0H4.68l7.679 12L4.68 24h6.963l7.677-12z" />
                </svg>
                Sign in with Plex
              </Button>
            </div>
          </div>

          <div className="text-muted-foreground text-center text-xs text-balance">
            By continuing, you agree to the{" "}
            <a
              href="https://www.plex.tv/about/privacy-legal/plex-terms-of-service/"
              target="_blank"
              rel="noopener noreferrer"
              className="hover:text-primary underline underline-offset-4"
            >
              Terms of Service
            </a>{" "}
            and{" "}
            <a
              href="https://www.plex.tv/about/privacy-legal/"
              target="_blank"
              rel="noopener noreferrer"
              className="hover:text-primary underline underline-offset-4"
            >
              Privacy Policy
            </a>
            .
          </div>
        </div>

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
