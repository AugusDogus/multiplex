import { Config, Effect, Schema as S } from "effect";

/** Bundle and package identifiers from apps/apple/xtool.yml and apps/android/app/build.gradle.kts. */
const appleBundleIds = ["gg.multiplex.app", "gg.multiplex.ios"];
const androidPackage = "gg.multiplex.android";
/** Apple's documented example team ID. Replace it with APPLE_TEAM_ID before shipping a signed app. */
const placeholderTeamId = "ABCDE12345";
const linkPaths = ["/room/*", "/r/*", "/watch/*"];

const TeamId = S.String.check(S.isPattern(/^[A-Z0-9]{10}$/));
const fingerprint = /^(?:[0-9A-F]{2}:){31}[0-9A-F]{2}$/i;
const Fingerprints = S.String.check(
  S.makeFilter(
    (value: string) =>
      split(value).every((entry) => fingerprint.test(entry)) ||
      "Expected comma-separated colon-delimited SHA-256 certificate fingerprints",
  ),
);

function split(value: string) {
  return value
    .split(",")
    .map((entry) => entry.trim())
    .filter((entry) => entry.length > 0);
}

const json = (body: unknown) => JSON.stringify(body, null, 2) + "\n";

export const makeWellKnown = Effect.gen(function* () {
  const teamId = yield* Config.schema(TeamId, "APPLE_TEAM_ID").pipe(
    Config.withDefault(placeholderTeamId),
  );
  const fingerprints = split(
    yield* Config.schema(Fingerprints, "ANDROID_SHA256_CERT_FINGERPRINTS").pipe(
      Config.withDefault(""),
    ),
  ).map((entry) => entry.toUpperCase());

  const appleAppSiteAssociation = json({
    applinks: {
      details: [
        {
          appIDs: appleBundleIds.map((id) => `${teamId}.${id}`),
          components: linkPaths.map((path) => ({ "/": path })),
        },
      ],
    },
  });
  // Without fingerprints, publish an empty statement list instead of an unverifiable claim.
  const assetLinks = json(
    fingerprints.length === 0
      ? []
      : [
          {
            relation: ["delegate_permission/common.handle_all_urls"],
            target: {
              namespace: "android_app",
              package_name: androidPackage,
              sha256_cert_fingerprints: fingerprints,
            },
          },
        ],
  );
  const routes = new Map([
    ["/.well-known/apple-app-site-association", appleAppSiteAssociation],
    ["/.well-known/assetlinks.json", assetLinks],
  ]);

  return (path: string) => {
    const body = routes.get(path);
    return body === undefined
      ? undefined
      : new Response(body, {
          headers: {
            "content-type": "application/json",
            "cache-control": "public, max-age=3600",
          },
        });
  };
});
