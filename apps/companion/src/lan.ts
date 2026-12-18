import { defineContract, implement } from "@multiplex/capability";
import { Effect, Schema as S } from "effect";
import { RatingKey } from "./fields";

const Console = S.Literals(["gamecube", "wii", "ps2", "xbox"]);
const Profile = S.Struct({
  videoResolution: S.String,
  videoCodec: S.Literals(["h264", "mpeg2video"]),
  maxVideoBitrate: S.Int,
  decoder: S.Literals(["software", "ipu"]),
});
const profiles = {
  gamecube: {
    videoResolution: "240x180",
    videoCodec: "h264",
    maxVideoBitrate: 384,
    decoder: "software",
  },
  wii: {
    videoResolution: "640x360",
    videoCodec: "h264",
    maxVideoBitrate: 1200,
    decoder: "software",
  },
  ps2: {
    videoResolution: "640x480",
    videoCodec: "mpeg2video",
    maxVideoBitrate: 2500,
    decoder: "ipu",
  },
  xbox: {
    videoResolution: "640x480",
    videoCodec: "h264",
    maxVideoBitrate: 1500,
    decoder: "software",
  },
} as const satisfies Record<typeof Console.Type, typeof Profile.Type>;

export function consoleProfile(name: string | null) {
  if (name === null) return Response.json(profiles);
  return S.is(Console)(name)
    ? Response.json(profiles[name])
    : Response.json(
        { message: "Unknown console. Choose gamecube, wii, ps2 or xbox." },
        { status: 400 },
      );
}

const denied = S.TaggedStruct("DeniedPlexOrigin", { message: S.String });
const plan = defineContract({
  name: "companion.planConsoleStream",
  description: "Build a token-free Plex HLS plan for an allowlisted origin.",
  input: S.Struct({
    console: Console,
    serverUrl: S.String.check(S.isMaxLength(512)),
    ratingKey: RatingKey,
  }),
  output: S.Struct({
    profile: Profile,
    playlistUrl: S.String,
    params: S.Record(S.String, S.String),
  }),
  error: denied,
});

function plexOrigin(value: string, allowed: Set<string>) {
  // Reject paths (including dot segments), userinfo, queries and parser-normalized separators.
  if (!/^https?:\/\/(?:[a-z0-9.-]+|\[[a-f0-9:.]+\])(?::\d{1,5})?\/?$/i.test(value)) return;
  const url = URL.parse(value);
  if (!url) return;
  const host = url.hostname;
  // URL canonicalizes alternate IPv4 spellings and IPv4-mapped IPv6 before comparison.
  if (
    host.startsWith("169.254.") ||
    /^\[::(?:ffff:)?a9fe:/.test(host) ||
    /^\[fe[89ab]/.test(host) ||
    host === "[fd00:ec2::254]" ||
    /^metadata\.google\.internal\.?$/.test(host)
  )
    return;
  const port = url.port || (url.protocol === "https:" ? "443" : "80");
  if (allowed.has(host + ":" + port) || (port === "32400" && allowed.has(host))) return url.origin;
}

export function consoleCapability(allowlist: string) {
  const allowed = new Set(allowlist.split(",").map((entry) => entry.trim().toLowerCase()));
  return implement(plan, (input) => {
    const origin = plexOrigin(input.serverUrl, allowed);
    if (!origin)
      return Effect.fail(
        denied.make({
          message:
            "Use a bare HTTP(S) Plex origin and add its host and port to COMPANION_LAN_ALLOWLIST.",
        }),
      );
    const profile = profiles[input.console];
    const params = {
      path: "/library/metadata/" + input.ratingKey,
      protocol: "hls",
      waitForSegments: "1",
      directPlay: "0",
      directStream: "0",
      videoResolution: profile.videoResolution,
      videoCodec: profile.videoCodec,
      maxVideoBitrate: String(profile.maxVideoBitrate),
      audioCodec: "aac",
      "X-Plex-Client-Profile-Extra": `add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=mpegts&videoCodec=${profile.videoCodec}&audioCodec=aac)`,
    };
    const playlistUrl =
      origin + "/video/:/transcode/universal/start.m3u8?" + new URLSearchParams(params);
    return Effect.succeed({ profile, playlistUrl, params });
  });
}
