import { Result } from "effect";
import { Command, Copy } from "lucide-react";
import { Auth } from "../client/auth";
import { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { ProblemText } from "../components/ui/problem";
import type { Screen } from "./firstScreen";
import { Spinner } from "./Loading";
import { PageTitle } from "./PageTitle";
import { openPlexAuthPopup } from "./plexPin";
import { runResult } from "./run";
import { Storage } from "./storage";

/** Waiting for a PIN to be approved: in Plex's own window, or by hand on the emulator. */
export function Linking(props: {
  readonly screen: Extract<Screen, { readonly kind: "Linking" }>;
  readonly problem: Problem | null;
  readonly onRefused: (problem: Problem) => void;
  readonly onCancel: () => void;
}) {
  const { client, pin, authUrl } = props.screen;
  const { endpoints } = client.ctx;
  return (
    <main
      data-screen="linking"
      className="bg-background flex min-h-svh flex-col items-center justify-center p-6 md:p-10"
    >
      <PageTitle name="Sign in" />
      <section className="frost shadow-glass flex w-full max-w-sm flex-col items-center gap-6 rounded-2xl border bg-(--glass-card) p-6 text-center sm:p-8">
        <div className="bg-primary/10 text-primary flex size-12 items-center justify-center rounded-xl">
          <Command className="size-6" />
        </div>
        {endpoints.kind === "Live" && authUrl !== undefined ? (
          <>
            <div className="flex flex-col items-center gap-2">
              <h1 className="text-xl font-bold tracking-tight">Finish signing in on Plex</h1>
              <Spinner label="Waiting for Plex sign-in" />
            </div>
            <div className="flex w-full flex-col gap-2">
              <Button
                type="button"
                size="lg"
                className="w-full"
                onClick={() => {
                  const reopened = openPlexAuthPopup(authUrl);
                  if (reopened === null) {
                    Storage.savePendingAuth({ id: pin.id, code: pin.code });
                    window.location.assign(Auth.oauthUrl(client.ctx, pin, window.location.href));
                  }
                }}
              >
                Open Plex sign-in
              </Button>
              <Button type="button" variant="ghost" className="w-full" onClick={props.onCancel}>
                Cancel
              </Button>
            </div>
          </>
        ) : (
          <>
            <div className="flex flex-col items-center gap-2">
              <h1 className="text-xl font-bold tracking-tight">Link this browser</h1>
              <button
                type="button"
                aria-label={`Copy PIN ${pin.code.split("").join(" ")}`}
                onClick={() => void navigator.clipboard?.writeText(pin.code)}
                className="bg-muted hover:bg-accent relative cursor-pointer rounded-xl border px-9 py-3 font-mono text-3xl leading-none font-bold tracking-[0.25em] transition-colors"
              >
                {/* Tracking also pads the last digit; pull it back so the PIN sits centered. */}
                <span className="web-pin -mr-[0.25em]">{pin.code}</span>
                <Copy
                  aria-hidden="true"
                  className="text-muted-foreground absolute top-1/2 right-3 size-3.5 -translate-y-1/2"
                />
              </button>
            </div>
            {props.problem === null ? null : <ProblemText problem={props.problem} />}
            <div className="flex w-full flex-col gap-2">
              {endpoints.kind === "Emulator" ? (
                <Button
                  type="button"
                  size="lg"
                  className="w-full"
                  onClick={async () => {
                    const result = await runResult(
                      Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id),
                    );
                    if (Result.isFailure(result)) props.onRefused(Problem.of(result.failure));
                  }}
                >
                  Approve PIN
                </Button>
              ) : null}
              <Button type="button" variant="ghost" className="w-full" onClick={props.onCancel}>
                Cancel
              </Button>
            </div>
          </>
        )}
      </section>
    </main>
  );
}
