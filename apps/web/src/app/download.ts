/** Saving the file of a title or a photo from the server. */
import { Result } from "effect";
import { useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import { runResult } from "./run";

type Saving =
  | { readonly kind: "Idle" }
  | { readonly kind: "Downloading" }
  | { readonly kind: "Failed"; readonly problem: Problem };

const releaseDownloadMs = 60_000;

export function useDownload(client: WebClient, server: VerifiedServer, item: MediaItem) {
  const [state, setState] = useState<Saving>({ kind: "Idle" });
  async function save() {
    setState({ kind: "Downloading" });
    const result = await runResult(client.download(server, item));
    if (Result.isFailure(result))
      return setState({
        kind: "Failed",
        problem: Problem.of(result.failure, { before: `${item.title} was not downloaded.` }),
      });
    const href = URL.createObjectURL(result.success.blob);
    const link = document.createElement("a");
    link.href = href;
    link.download = result.success.filename;
    link.rel = "noopener";
    document.body.append(link);
    link.click();
    link.remove();
    setTimeout(() => URL.revokeObjectURL(href), releaseDownloadMs);
    setState({ kind: "Idle" });
  }
  return { available: Result.isSuccess(Library.downloadUrl(server, item)), state, save };
}
