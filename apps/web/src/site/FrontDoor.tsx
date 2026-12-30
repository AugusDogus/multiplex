import type { Problem } from "~/client/problem";
import { PlexTerms, SignInWithPlex } from "~/components/v1/SignIn";
import { useLayoutEffect } from "react";
import { AppWindow } from "./AppWindow";
import { Consoles } from "./Consoles";
import { Downloads } from "./Downloads";
import { Questions } from "./Questions";
import { creditsUrl, GitHubMark, notPlex, sourceUrl, Wordmark } from "./Site";
import { Together } from "./Together";
import "./front.css";

type SignInProps = {
  readonly error: Problem | undefined;
  readonly signingIn: boolean;
  readonly onSignIn: () => void;
};

/**
 * What multiplex.gg shows someone who is not signed in: the app itself, live under a painted sky,
 * then what it is good for, and the way in.
 */
export function FrontDoor(
  props: SignInProps & {
    /** The picture of the first view is there. */
    readonly onFirstView?: () => void;
    /**
     * Somebody is about to sign in. Not on every visit: Plex takes only 25 sign-in requests in five
     * minutes from one connection, and refuses good codes as well once they are used up.
     */
    readonly onSignInLikely?: () => void;
  },
) {
  // The paintings are of an evening, so the page and the menus of the app in it are dark.
  useLayoutEffect(() => {
    const root = document.documentElement;
    const { className } = root;
    const { colorScheme } = root.style;
    root.classList.remove("light");
    root.classList.add("dark");
    root.style.colorScheme = "dark";
    return () => {
      root.className = className;
      root.style.colorScheme = colorScheme;
    };
  }, []);
  return (
    <div className="site">
      <div className="site-sky">
        <header className="site-header">
          <Wordmark />
          <a href={sourceUrl} aria-label="Multiplex on GitHub">
            <GitHubMark />
          </a>
        </header>
        <main data-screen="connect" className="site-hero">
          <h1>A better app for Plex.</h1>
          <p className="site-says">Watch with friends, download for later, and never see an ad.</p>
          <div
            className="site-enter"
            onPointerEnter={() => props.onSignInLikely?.()}
            onFocus={() => props.onSignInLikely?.()}
          >
            <SignInWithPlex
              error={props.error}
              signingIn={props.signingIn}
              onSignIn={props.onSignIn}
              className="site-sign-in"
            />
            <PlexTerms />
          </div>
        </main>
        <AppWindow
          onSignIn={props.onSignIn}
          onSignInLikely={() => props.onSignInLikely?.()}
          onFirstView={() => props.onFirstView?.()}
        />
      </div>
      <Together />
      <Consoles />
      <Downloads />
      <Questions />
      <footer className="site-footer">
        <nav aria-label="More">
          <a href="/about">About</a>
          <a href="/privacy">Privacy</a>
          <a href={sourceUrl}>GitHub</a>
        </nav>
        <p>
          {notPlex} The films are <a href={creditsUrl}>open films by the Blender Foundation</a>, CC
          BY.
        </p>
      </footer>
    </div>
  );
}
