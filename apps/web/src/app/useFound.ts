/** Searching every server of the account for what is typed. */
import { Result } from "effect";
import { useEffect, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Problem } from "../client/problem";
import { type FoundGroup, Palette } from "./palette";
import { runResult } from "./run";

const debounceMs = 150;

export type Results =
  | { readonly kind: "Idle" }
  | { readonly kind: "Searching"; readonly query: string }
  | { readonly kind: "Failed"; readonly query: string; readonly problem: Problem }
  | {
      readonly kind: "Found";
      readonly query: string;
      readonly groups: readonly FoundGroup[];
      /** Servers that could not be searched, so missing results are not a mystery. */
      readonly failed: readonly string[];
    };

/** Without `servers`, which the account has not named yet, the search waits for them. */
export function useFound(
  client: WebClient,
  servers: readonly VerifiedServer[] | undefined,
  text: string,
): Results {
  const [results, setResults] = useState<Results>({ kind: "Idle" });
  const query = text.trim();
  useEffect(() => {
    if (query.length === 0) return setResults({ kind: "Idle" });
    if (servers === undefined) return setResults({ kind: "Searching", query });
    let cancelled = false;
    const timer = setTimeout(() => {
      // What was found stays until there is something better, also when another server joins.
      setResults((now) => (now.kind === "Found" ? now : { kind: "Searching", query }));
      void Promise.all(
        servers.map(async (server) => ({
          server,
          result: await runResult(client.search(server, query)),
        })),
      ).then((answers) => {
        if (cancelled) return;
        const found = answers.flatMap(({ server, result }) =>
          Result.isSuccess(result) ? [{ server, ...result.success }] : [],
        );
        const failures = answers.flatMap(({ server, result }) =>
          Result.isFailure(result) ? [{ name: server.name, why: Problem.of(result.failure) }] : [],
        );
        const [first] = failures;
        setResults(
          found.length === 0 && first !== undefined
            ? { kind: "Failed", query, problem: first.why }
            : {
                kind: "Found",
                query,
                groups: Palette.merge(found),
                failed: failures.map((failure) => failure.name),
              },
        );
      });
    }, debounceMs);
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
  }, [client, servers, query]);
  return results;
}
