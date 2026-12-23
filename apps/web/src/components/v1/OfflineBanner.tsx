import { WifiOff } from "lucide-react";
import { useSyncExternalStore } from "react";

function subscribe(listener: () => void) {
  window.addEventListener("online", listener);
  window.addEventListener("offline", listener);
  return () => {
    window.removeEventListener("online", listener);
    window.removeEventListener("offline", listener);
  };
}

/** Says so while the device has no network. */
export function OfflineBanner() {
  const online = useSyncExternalStore(
    subscribe,
    () => navigator.onLine,
    () => true,
  );
  if (online) return null;
  return (
    <div
      role="status"
      className="bg-popover text-popover-foreground fixed top-3 left-1/2 z-50 flex -translate-x-1/2 items-center gap-2 rounded-full border px-3.5 py-2 text-sm shadow-lg/5"
    >
      <WifiOff className="text-warning size-4 shrink-0" aria-hidden="true" />
      Offline, waiting to reconnect
    </div>
  );
}
