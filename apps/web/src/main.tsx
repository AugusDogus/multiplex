import "use-skelly/style.css";
import "./styles/globals.css";
import { type ReactNode, StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { About } from "./site/About";
import { Front } from "./site/Front";
import { Privacy } from "./site/Privacy";
import { TextPage } from "./site/Site";

const element = document.getElementById("root");
if (!element) throw new Error('index.html is missing <div id="root">; the app cannot mount.');
const root = createRoot(element);
const show = (page: ReactNode) => root.render(<StrictMode>{page}</StrictMode>);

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
  default:
    import("./app/start").then(
      ({ Start }) => show(<Start />),
      () =>
        show(
          <TextPage
            title="The app did not load"
            lead="Check your network connection, then reload this page. A sign-in saved in this browser is still there."
          />,
        ),
    );
}
