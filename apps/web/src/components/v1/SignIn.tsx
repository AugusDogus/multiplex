import { CircleAlert } from "lucide-react";
import type { ReactNode } from "react";
import type { Problem } from "~/client/problem";
import { Button } from "~/components/ui/button";
import { ProblemDetails } from "~/components/ui/problem";
import { cn } from "~/lib/utils";

/** "Sign in with Plex", and why the last try failed. */
export function SignInWithPlex(props: {
  readonly error: Problem | undefined;
  readonly signingIn: boolean;
  readonly onSignIn: () => void;
  readonly className?: string;
}) {
  return (
    <div className="flex flex-col gap-4">
      {props.error ? (
        <div
          className="border-destructive/24 bg-destructive/8 flex items-start gap-3 rounded-lg border p-3 text-sm"
          role="alert"
        >
          <CircleAlert aria-hidden="true" className="text-destructive mt-0.5 size-4 shrink-0" />
          <div>
            <p className="font-medium">{props.error.title ?? "Couldn’t sign in"}</p>
            <p className="text-muted-foreground mt-0.5 text-xs leading-5 text-pretty">
              {props.error.text}
            </p>
            <ProblemDetails problem={props.error} />
          </div>
        </div>
      ) : null}
      <Button
        type="button"
        onClick={props.onSignIn}
        loading={props.signingIn}
        className={cn("w-full", props.className)}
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
  );
}

/** What the button agrees to, and whose terms they are. */
export function PlexTerms({ className }: { readonly className?: string }) {
  return (
    <p className={cn("text-muted-foreground text-xs text-balance", className)}>
      By signing in, you agree to{" "}
      <PlexLink href="https://www.plex.tv/about/privacy-legal/plex-terms-of-service/">
        Plex’s Terms of Service
      </PlexLink>{" "}
      and <PlexLink href="https://www.plex.tv/about/privacy-legal/">Plex’s Privacy Policy</PlexLink>
      .
    </p>
  );
}

export const notPlex = "Multiplex is not affiliated with or endorsed by Plex.";

function PlexLink(props: { readonly href: string; readonly children: ReactNode }) {
  return (
    <a
      href={props.href}
      target="_blank"
      rel="noopener noreferrer"
      className="hover:text-foreground underline underline-offset-4"
    >
      {props.children}
    </a>
  );
}
