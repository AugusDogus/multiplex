import { Schema as S } from "effect";

/** fetch() rejected before any HTTP status arrived (DNS, TLS, CORS, refused, aborted). */
export class NetworkError extends S.TaggedError<NetworkError>()("NetworkError", {
  operation: S.String,
  url: S.String,
  message: S.String,
}) {}

/** The server answered, but not with a 2xx status. */
export class HttpStatusError extends S.TaggedError<HttpStatusError>()("HttpStatusError", {
  operation: S.String,
  url: S.String,
  status: S.Int,
  message: S.String,
}) {}

/** The server answered 2xx, but the body did not match the expected Plex shape. */
export class DecodeError extends S.TaggedError<DecodeError>()("DecodeError", {
  operation: S.String,
  url: S.String,
  message: S.String,
}) {}

export class PinExpired extends S.TaggedError<PinExpired>()("PinExpired", {
  pinId: S.Int,
  message: S.String,
}) {}

export class NoServerFound extends S.TaggedError<NoServerFound>()("NoServerFound", {
  message: S.String,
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
  message: S.String,
}) {}

export class ItemNotFound extends S.TaggedError<ItemNotFound>()("ItemNotFound", {
  key: S.String,
  message: S.String,
}) {}

/** A Plex key was not a server-relative path, so no authenticated request was made for it. */
export class UnsafeServerPath extends S.TaggedError<UnsafeServerPath>()("UnsafeServerPath", {
  key: S.String,
  message: S.String,
}) {}

export class SyncPlayError extends S.TaggedError<SyncPlayError>()("SyncPlayError", {
  reason: S.Literals(["ConnectFailed", "Timeout", "NotConnected", "UnsafeEndpoint"]),
  message: S.String,
}) {}

export class PlaybackUnsupported extends S.TaggedError<PlaybackUnsupported>()(
  "PlaybackUnsupported",
  {
    ratingKey: S.String,
    message: S.String,
  },
) {}

/** The DVR guide has no on-air program with a playable stream for this channel right now. */
export class LiveTvUnavailable extends S.TaggedError<LiveTvUnavailable>()("LiveTvUnavailable", {
  channelId: S.String,
  message: S.String,
}) {}

/** A text subtitle could not be fetched or turned into WebVTT for the browser's own renderer. */
export class SubtitleUnavailable extends S.TaggedError<SubtitleUnavailable>()(
  "SubtitleUnavailable",
  {
    streamId: S.Int,
    message: S.String,
  },
) {}

/** The item is of a kind no Plex playlist can hold (a Live TV channel, a folder). */
export class PlaylistUnsupported extends S.TaggedError<PlaylistUnsupported>()(
  "PlaylistUnsupported",
  { ratingKey: S.String, message: S.String },
) {}

/** plex.tv refused to switch Plex Home profile, almost always because the PIN was wrong. */
export class HomePinRejected extends S.TaggedError<HomePinRejected>()("HomePinRejected", {
  uuid: S.String,
  message: S.String,
}) {}

/** A plex.tv XML body was not well-formed enough to read its elements. */
export class XmlMalformed extends S.TaggedError<XmlMalformed>()("XmlMalformed", {
  operation: S.String,
  message: S.String,
}) {}

/**
 * The account's `experience` setting on plex.tv is not the JSON object Plex Web writes, so
 * changing a pin would overwrite settings this client cannot read.
 */
export class SidebarSettingsUnreadable extends S.TaggedError<SidebarSettingsUnreadable>()(
  "SidebarSettingsUnreadable",
  { message: S.String },
) {}

export type RequestError = NetworkError | HttpStatusError | DecodeError;
