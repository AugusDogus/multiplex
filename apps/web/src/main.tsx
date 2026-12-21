import "@multiplex/tokens/multiplex.css";
import "use-skelly/style.css";
import "./components/ui/ui.css";
import "./app/app.css";
import { StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { App } from "./app/App";

const root = document.getElementById("root");
if (!root) throw new Error('index.html is missing <div id="root">; the app cannot mount.');
createRoot(root).render(
  <StrictMode>
    <App />
  </StrictMode>,
);
