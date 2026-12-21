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
    catch: (cause) =>
      new NetworkError({
        operation,
        url: redact(url),
        message: `${operation} could not reach ${url.origin}: ${String(cause)}. Check the server is running and reachable from this browser (CORS, TLS, firewall).`,
      }),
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
              Effect.fail(
                new HttpStatusError({
                  operation,
                  url: redact(url),
                  status: response.status,
                  message: `${operation} failed with HTTP ${response.status}${body ? `: ${body.slice(0, 200)}` : ""}.${response.status === 401 ? " The Plex token is missing or no longer valid; sign in again." : ""}`,
                }),
              ),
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
          new DecodeError({
            operation,
            url: redact(url),
            message: `${operation} returned a body that is not JSON: ${String(cause)}`,
          }),
      }),
    ),
    Effect.flatMap((json) =>
      decode(json).pipe(
        Effect.mapError(
          (error) =>
            new DecodeError({
              operation,
              url: redact(url),
              message: `${operation} returned an unexpected shape: ${error.message}`,
            }),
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
          new DecodeError({
            operation,
            url: redact(url),
            message: `${operation} returned a body that could not be read as text: ${String(cause)}`,
          }),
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
          new DecodeError({
            operation,
            url: redact(url),
            message: `${operation} returned a body that could not be read: ${String(cause)}`,
          }),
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

export function redact(url: URL) {
  const copy = new URL(url);
  if (copy.searchParams.has("X-Plex-Token")) copy.searchParams.set("X-Plex-Token", "redacted");
  return copy.href;
}
