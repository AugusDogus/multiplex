const key = "mpx.clientId";

/**
 * The random ID that Plex lists this browser under, made once. Without storage it is a new one each
 * time. Apart from `Storage`, so that the front door can use it before there is an app.
 */
export function clientIdentifier() {
  try {
    const existing = localStorage.getItem(key);
    if (existing) return existing;
    const created = crypto.randomUUID();
    localStorage.setItem(key, created);
    return created;
  } catch {
    return crypto.randomUUID();
  }
}
