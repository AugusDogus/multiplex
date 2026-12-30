import { Component, type CSSProperties, type ReactNode, useState } from "react";
import type { Demo } from "./demo/Demo";
import narrow from "./pictures/app-narrow.webp";
import wide from "./pictures/app-wide.webp";

type SwatchVars = CSSProperties & Record<"--swatch", string>;

/** The app's own colors, and the themes that come with it. */
const themes: readonly {
  readonly name: string;
  readonly id: string | null;
  readonly swatch: string;
}[] = [
  { name: "Plain", id: null, swatch: "oklch(0.2 0 0)" },
  { name: "Ocean", id: "builtin:ocean:dark", swatch: "oklch(0.45 0.08 230)" },
  { name: "Ember", id: "builtin:ember:dark", swatch: "oklch(0.45 0.07 60)" },
  { name: "Grove", id: "builtin:grove:dark", swatch: "oklch(0.42 0.05 165)" },
  { name: "Iris", id: "builtin:iris:dark", swatch: "oklch(0.42 0.1 305)" },
];

/** Whatever goes wrong in the live app, the page around it stays, with the picture in its place. */
class Safely extends Component<
  { readonly otherwise: ReactNode; readonly children: ReactNode },
  { readonly hasFailed: boolean }
> {
  override state = { hasFailed: false };
  static getDerivedStateFromError() {
    return { hasFailed: true };
  }
  override render() {
    return this.state.hasFailed ? this.props.otherwise : this.props.children;
  }
}

/** The app in the page: a picture of it at first, and the app itself as soon as it has loaded. */
export function AppWindow(props: {
  readonly onSignIn: () => void;
  readonly onSignInLikely: () => void;
  readonly onFirstView: () => void;
}) {
  const [live, setLive] = useState<{ readonly Demo: typeof Demo }>();
  /** Without the live app its picture stays. */
  const seen = () => {
    props.onFirstView();
    import("./demo/Demo").then(setLive, () => {});
  };
  const [theme, setTheme] = useState<string | null>(null);
  const picture = (
    <picture>
      <source media="(width < 48rem)" srcSet={narrow} />
      <img
        src={wide}
        alt="A library of twelve films in Multiplex"
        fetchPriority="high"
        onLoad={seen}
        onError={seen}
      />
    </picture>
  );
  return (
    <section aria-label="Try the app" className="site-app">
      <div className="site-window">
        {live === undefined ? (
          picture
        ) : (
          <Safely otherwise={picture}>
            <live.Demo
              theme={theme}
              onSignIn={props.onSignIn}
              onSignInLikely={props.onSignInLikely}
              onTogether={() =>
                document.getElementById("together")?.scrollIntoView({ behavior: "smooth" })
              }
            />
          </Safely>
        )}
      </div>
      <div role="group" aria-label="Theme" className="site-swatches">
        {themes.map(({ name, id, swatch }) => {
          const color: SwatchVars = { "--swatch": swatch };
          return (
            <button
              key={name}
              type="button"
              aria-label={name}
              aria-pressed={id === theme}
              style={color}
              onClick={() => setTheme(id)}
            />
          );
        })}
      </div>
    </section>
  );
}
