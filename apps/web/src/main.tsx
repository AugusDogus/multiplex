import "use-skelly/style.css";
import "./styles/globals.css";
import { type ReactNode, StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { readEarly } from "./app/pageStore";
import { readEarlyPictures } from "./app/pictureStore";
import { About } from "./site/About";
import { Front } from "./site/Front";
import { Privacy } from "./site/Privacy";
import { TextPage } from "./site/Site";

const element = document.getElementById("root");
if (!element) throw new Error('index.html is missing <div id="root">; the app cannot mount.');
const root = createRoot(element);
const show = (page: ReactNode) => root.render(<StrictMode>{page}</StrictMode>);

/**
 * The longest that the first page waits for what was read before. That is there long before, unless
 * the computer is very busy: then the plain ground is better than empty boxes for a moment.
 */
const keptMs = 250;

// The script in index.html has decided this already, to fetch the right files first.
switch (document.documentElement.dataset["page"]) {
  case "front":
    show(<Front />);
    break;
  case "about":
    show(<About />);
    break;
  case "privacy":
    show(<Privacy />);
    break;
  default: {
    // What pages had last time is read while the app is on its way.
    const kept = Promise.all([readEarly(), readEarlyPictures()]);
    import("./app/start").then(
      async ({ Start }) => {
        // It is there by now, but its turn comes after the app's own start. A slow disk is not
        // waited for: its pages then come right after the first frame.
        await Promise.race([kept, new Promise((done) => setTimeout(done, keptMs))]);
        show(<Start />);
      },
      () =>
        show(
          <TextPage
            title="The app did not load"
            lead="Check your network connection, then reload this page. A sign-in saved in this browser is still there."
          />,
        ),
    );
  }
}
