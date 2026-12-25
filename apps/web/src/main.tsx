import "use-skelly/style.css";
import "./styles/globals.css";
import { StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { App } from "./app/App";
import { TooltipProvider } from "./components/ui/tooltip";
import { ThemeProvider } from "./lib/themes/use-theme";

const root = document.getElementById("root");
if (!root) throw new Error('index.html is missing <div id="root">; the app cannot mount.');
createRoot(root).render(
  <StrictMode>
    <ThemeProvider>
      <TooltipProvider>
        <App />
      </TooltipProvider>
    </ThemeProvider>
  </StrictMode>,
);
