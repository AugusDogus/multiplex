import { CSPProvider } from "@base-ui/react/csp-provider";
import { TooltipProvider } from "../components/ui/tooltip";
import { ThemeProvider } from "../lib/themes/use-theme";
import { NotFound } from "../site/NotFound";
import { SitePage } from "../site/sitePage";
import { App } from "./App";
import { CrashGuard } from "./CrashPage";

const reload = () => window.location.reload();

/** The app and all that it needs, in a file of its own: `main.tsx` loads it. */
export function Start() {
  return (
    <CrashGuard onStartOver={reload}>
      {/* The page's security policy blocks them; `globals.css` has the rules instead. */}
      <CSPProvider disableStyleElements>
        <ThemeProvider>
          <TooltipProvider>
            {SitePage.of(window.location.href) === "NotFound" ? <NotFound /> : <App />}
          </TooltipProvider>
        </ThemeProvider>
      </CSPProvider>
    </CrashGuard>
  );
}
