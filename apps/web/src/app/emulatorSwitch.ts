/**
 * Whether this build can talk to the local emulator at all. Dev servers can. A production build
 * only does when it was made with `VITE_MPX_EMULATOR=1`, as the browser tests are.
 */
const isAvailable = () => import.meta.env.DEV || import.meta.env["VITE_MPX_EMULATOR"] === "1";

const loopback: ReadonlySet<string> = new Set(["localhost", "127.0.0.1", "[::1]"]);

const defaultOrigin = "http://127.0.0.1:32401";

/** The origin of an address on this computer, or undefined for any other. */
function local(address: string): string | undefined {
  if (!URL.canParse(address)) return undefined;
  const url = new URL(address);
  return /^https?:$/.test(url.protocol) && loopback.has(url.hostname) ? url.origin : undefined;
}

/**
 * The `?emulator=<address>` switch. Whoever wrote a link chooses what it says, so an address
 * anywhere but on this computer is never used: it could stand in for Plex's sign-in.
 */
export const EmulatorSwitch = {
  get available(): boolean {
    return isAvailable();
  },
  defaultOrigin,
  local,
  /** What the sign-in page offers for the current address, if anything. */
  offered: (search: string, enabled: boolean = isAvailable()): string | undefined => {
    const address = enabled ? new URLSearchParams(search).get("emulator") : null;
    return address === null ? undefined : (local(address) ?? defaultOrigin);
  },
} as const;
