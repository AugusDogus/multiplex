import { Effect, Schema as S } from "effect";
import { ClientIdentity } from "./config";
import { DecodeError, HttpStatusError, NetworkError } from "./errors";

export type RequestOptions = {
  readonly identity: ClientIdentity;
  readonly method?: "GET" | "POST" | "PUT" | "DELETE";
  readonly token?: string;
  readonly body?: unknown;
  readonly timeoutMs?: number;
  /** Defaults to JSON; subtitle files and plex.tv XML ask for their own types. */
  readonly accept?: string;
  /** Extra headers, applied over the client identity (for example `X-Plex-Product`). */
  readonly headers?: Readonly<Record<string, string>>;
};

const defaultTimeoutMs = 10_000;

/** Who was asked, as a viewer knows them. */
const nameOf = (url: URL) =>
  url.hostname === "plex.tv" || url.hostname.endsWith(".plex.tv") ? "Plex" : "The Plex server";

const offline = () => typeof navigator !== "undefined" && navigator.onLine === false;

/** Errors in plain words, which every request to Plex or a server shares. */
export const RequestFailure = {
  unreachable: (operation: string, url: URL, cause: unknown) =>
    new NetworkError({
      operation,
      url: redact(url),
      message: offline()
        ? "This device is offline. Connect it to a network, then try again."
        : `${nameOf(url)} did not answer. Check your connection, then try again.`,
      detail: `${operation}: could not reach ${url.origin}. ${String(cause)}`,
    }),

  refused: (operation: string, url: URL, status: number, body: string) =>
    new HttpStatusError({
      operation,
      url: redact(url),
      status,
      message: refusal(nameOf(url), status),
      detail: `${operation}: HTTP ${status}${body ? `: ${body.slice(0, 200)}` : ""}`,
    }),

  unreadable: (operation: string, url: URL, why: string) =>
    new DecodeError({
      operation,
      url: redact(url),
      message: `${nameOf(url)} gave an answer that Multiplex does not understand. Try again later.`,
      detail: `${operation}: ${why}`,
    }),
} as const;

function refusal(who: string, status: number) {
  if (status === 401)
    return `${who} no longer accepts this sign-in. Reload this page to connect again.`;
  if (status === 403) return `${who} does not let this account do that.`;
  if (status === 404) return `${who} does not have it any more.`;
  if (status === 429) return `${who} is getting too many requests. Wait a minute, then try again.`;
  return status >= 500
    ? `${who} has a problem right now. Try again in a moment.`
    : `${who} refused the request. Try again, or reload this page.`;
}

function send(operation: string, url: URL, options: RequestOptions) {
  const headers: Record<string, string> = {
    Accept: options.accept ?? "application/json",
    ...ClientIdentity.headers(options.identity),
    ...options.headers,
  };
  if (options.token) headers["X-Plex-Token"] = options.token;
  if (options.body !== undefined) headers["Content-Type"] = "application/json";
  return Effect.tryPromise({
    try: (signal) =>
      fetch(url, {
        method: options.method ?? "GET",
        headers,
        // Never follow redirects: a token could leak off-origin, and an unauthenticated
        // `/identity` probe could be redirected to spoof another server's identity.
        redirect: "error",
        signal: AbortSignal.any([
          signal,
          AbortSignal.timeout(options.timeoutMs ?? defaultTimeoutMs),
        ]),
        ...(options.body === undefined ? {} : { body: JSON.stringify(options.body) }),
      }),
    catch: (cause) => RequestFailure.unreachable(operation, url, cause),
  }).pipe(
    Effect.flatMap((response) =>
      response.ok
        ? Effect.succeed(response)
        : Effect.tryPromise({
            try: () => response.text(),
            catch: () => "",
          }).pipe(
            Effect.orElseSucceed(() => ""),
            Effect.flatMap((body) =>
              Effect.fail(RequestFailure.refused(operation, url, response.status, body)),
            ),
          ),
    ),
  );
}

/** One Plex JSON call, decoded at the boundary. Tokens never appear in error URLs. */
export function requestJson<A>(
  operation: string,
  url: URL,
  schema: S.Decoder<A>,
  options: RequestOptions,
) {
  const decode = S.decodeUnknownEffect(schema);
  return send(operation, url, options).pipe(
    Effect.flatMap((response) =>
      Effect.tryPromise({
        try: () => response.json(),
        catch: (cause) =>
          RequestFailure.unreadable(operation, url, `the answer is not JSON. ${String(cause)}`),
      }),
    ),
    Effect.flatMap((json) =>
      decode(json).pipe(
        Effect.mapError((error) =>
          RequestFailure.unreadable(operation, url, `unexpected shape. ${error.message}`),
        ),
      ),
    ),
  );
}

/** One call whose body is text (subtitle files, plex.tv XML). */
export function requestText(operation: string, url: URL, options: RequestOptions) {
  return send(operation, url, options).pipe(
    Effect.flatMap((response) =>
      Effect.tryPromise({
        try: () => response.text(),
        catch: (cause) =>
          RequestFailure.unreadable(operation, url, `the answer is not text. ${String(cause)}`),
      }),
    ),
  );
}

/** One call whose body is binary (artwork, a file to save). */
export function requestBlob(operation: string, url: URL, options: RequestOptions) {
  return send(operation, url, { accept: "*/*", ...options }).pipe(
    Effect.flatMap((response) =>
      Effect.tryPromise({
        try: () => response.blob(),
        catch: (cause) =>
          RequestFailure.unreadable(operation, url, `the answer broke off. ${String(cause)}`),
      }),
    ),
  );
}

/** A call whose body we do not need (for example `204 No Content`). */
export function requestVoid(operation: string, url: URL, options: RequestOptions) {
  return send(operation, url, options).pipe(
    // Drain the body so the connection is released; its content is irrelevant.
    Effect.flatMap((response) =>
      Effect.promise(() => response.arrayBuffer().catch(() => undefined)),
    ),
    Effect.asVoid,
  );
}

function redact(url: URL) {
  const copy = new URL(url);
  if (copy.searchParams.has("X-Plex-Token")) copy.searchParams.set("X-Plex-Token", "redacted");
  return copy.href;
}
