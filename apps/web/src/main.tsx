import "use-skelly/style.css";
import "./styles/globals.css";
import { CSPProvider } from "@base-ui/react/csp-provider";
import { StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { App } from "./app/App";
import { CrashGuard } from "./app/CrashPage";
import { TooltipProvider } from "./components/ui/tooltip";
import { ThemeProvider } from "./lib/themes/use-theme";

const root = document.getElementById("root");
if (!root) throw new Error('index.html is missing <div id="root">; the app cannot mount.');
const reload = () => window.location.reload();
createRoot(root).render(
  <StrictMode>
    <CrashGuard onStartOver={reload}>
      {/* The page's security policy blocks them; `globals.css` has the rules instead. */}
      <CSPProvider disableStyleElements>
        <ThemeProvider>
          <TooltipProvider>
            <App />
          </TooltipProvider>
        </ThemeProvider>
      </CSPProvider>
    </CrashGuard>
  </StrictMode>,
);
