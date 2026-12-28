import { Schema as S } from "effect";

/**
 * In every error here `message` is for viewers: what happened, what is still fine and what to do,
 * without status codes, addresses or JSON. Those go in `detail`.
 */
const words = { message: S.String, detail: S.optionalKey(S.String) };
/** For errors that always leave something technical out. */
const explained = { message: S.String, detail: S.String };

/** fetch() rejected before any HTTP status arrived (DNS, TLS, CORS, refused, aborted). */
export class NetworkError extends S.TaggedError<NetworkError>()("NetworkError", {
  operation: S.String,
  url: S.String,
  ...explained,
}) {}

/** The server answered, but not with a 2xx status. */
export class HttpStatusError extends S.TaggedError<HttpStatusError>()("HttpStatusError", {
  operation: S.String,
  url: S.String,
  status: S.Int,
  ...explained,
}) {}

/** The server answered 2xx, but the body did not match the expected Plex shape. */
export class DecodeError extends S.TaggedError<DecodeError>()("DecodeError", {
  operation: S.String,
  url: S.String,
  ...explained,
}) {}

export class PinExpired extends S.TaggedError<PinExpired>()("PinExpired", {
  pinId: S.Int,
  ...words,
}) {}

export class NoServerFound extends S.TaggedError<NoServerFound>()("NoServerFound", {
  ...words,
}) {}

export const ConnectionAttempt = S.Struct({ uri: S.String, outcome: S.String });
export type ConnectionAttempt = typeof ConnectionAttempt.Type;

/** One of the account's servers, and whether it answered just now. */
export const ServerChoice = S.Struct({
  machineIdentifier: S.String,
  name: S.String,
  reachable: S.Boolean,
});
export type ServerChoice = typeof ServerChoice.Type;

/** Every advertised connection for a server failed, was refused, or answered with another machine ID. */
export class ServerUnreachable extends S.TaggedError<ServerUnreachable>()("ServerUnreachable", {
  name: S.String,
  machineIdentifier: S.String,
  attempts: S.Array(ConnectionAttempt),
  /** Whether something answered at one of its addresses, only not as it should. */
  answered: S.optionalKey(S.Boolean),
  /** Every server of the account, when the whole account was being opened. */
  servers: S.optionalKey(S.Array(ServerChoice)),
  ...words,
}) {}

export class ItemNotFound extends S.TaggedError<ItemNotFound>()("ItemNotFound", {
  key: S.String,
  ...words,
}) {}

/** A Plex key was not a server-relative path, so no authenticated request was made for it. */
export class UnsafeServerPath extends S.TaggedError<UnsafeServerPath>()("UnsafeServerPath", {
  key: S.String,
  ...words,
}) {}

export class SyncPlayError extends S.TaggedError<SyncPlayError>()("SyncPlayError", {
  reason: S.Literals(["ConnectFailed", "Timeout", "NotConnected", "UnsafeEndpoint"]),
  ...words,
}) {}

export class PlaybackUnsupported extends S.TaggedError<PlaybackUnsupported>()(
  "PlaybackUnsupported",
  {
    ratingKey: S.String,
    ...words,
  },
) {}

/** The DVR guide has no on-air program with a playable stream for this channel right now. */
export class LiveTvUnavailable extends S.TaggedError<LiveTvUnavailable>()("LiveTvUnavailable", {
  channelId: S.String,
  ...words,
}) {}

/** A text subtitle could not be fetched or turned into WebVTT for the browser's own renderer. */
export class SubtitleUnavailable extends S.TaggedError<SubtitleUnavailable>()(
  "SubtitleUnavailable",
  {
    streamId: S.Int,
    ...words,
  },
) {}

/** The item is of a kind no Plex playlist can hold (a Live TV channel, a folder). */
export class PlaylistUnsupported extends S.TaggedError<PlaylistUnsupported>()(
  "PlaylistUnsupported",
  { ratingKey: S.String, ...words },
) {}

/** plex.tv refused to switch Plex Home profile, almost always because the PIN was wrong. */
export class HomePinRejected extends S.TaggedError<HomePinRejected>()("HomePinRejected", {
  uuid: S.String,
  ...words,
}) {}

/** A plex.tv XML body was not well-formed enough to read its elements. */
export class XmlMalformed extends S.TaggedError<XmlMalformed>()("XmlMalformed", {
  operation: S.String,
  ...words,
}) {}

/**
 * The account's `experience` setting on plex.tv is not the JSON object Plex Web writes, so
 * changing a pin would overwrite settings this client cannot read.
 */
export class SidebarSettingsUnreadable extends S.TaggedError<SidebarSettingsUnreadable>()(
  "SidebarSettingsUnreadable",
  words,
) {}

export type RequestError = NetworkError | HttpStatusError | DecodeError;
