import "@multiplex/tokens/multiplex.css";
import "use-skelly/style.css";
import "./components/ui/ui.css";
import "./styles/globals.css";
import { StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { App } from "./app/App";
import { ToastProvider } from "./components/ui/toast";
import { TooltipProvider } from "./components/ui/tooltip";
import { ThemeProvider } from "./lib/themes/use-theme";

const root = document.getElementById("root");
if (!root) throw new Error('index.html is missing <div id="root">; the app cannot mount.');
createRoot(root).render(
  <StrictMode>
    <ThemeProvider>
      <ToastProvider>
        <TooltipProvider>
          <App />
        </TooltipProvider>
      </ToastProvider>
    </ThemeProvider>
  </StrictMode>,
);
