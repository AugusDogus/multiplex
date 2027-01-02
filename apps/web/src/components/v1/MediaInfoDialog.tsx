import { Result } from "effect";
import { ChevronDown, ExternalLink, FileVideo } from "lucide-react";
import { useEffect, useState } from "react";
import { runResult } from "~/app/run";
import type { VerifiedServer } from "~/client/discovery";
import { Format } from "~/client/format";
import type { WebClient } from "~/client/index";
import type { MediaItem, Stream } from "~/client/library";
import { Xml } from "~/client/xml";
import { Badge } from "~/components/ui/badge";
import { Button } from "~/components/ui/button";
import {
  Dialog,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogPanel,
  DialogPopup,
  DialogTitle,
} from "~/components/ui/dialog";
import { Problem } from "~/client/problem";
import { ProblemText } from "~/components/ui/problem";
import { Skeleton } from "~/components/ui/skeleton";
import { Spinner } from "~/components/ui/spinner";
import { cn } from "~/lib/utils";

export interface MediaInfoDialogProps {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly item: MediaItem | null;
  readonly open: boolean;
  readonly onOpenChange: (open: boolean) => void;
}

interface InfoRow {
  readonly label: string;
  readonly value: string;
}

function formatBytes(bytes: number): string {
  if (bytes < 1024) return `${bytes} B`;
  const units = ["KB", "MB", "GB", "TB"];
  let value = bytes;
  let index = -1;
  while (value >= 1024 && index < units.length - 1) {
    value /= 1024;
    index += 1;
  }
  return `${value.toFixed(value >= 100 ? 0 : 2)} ${units[index] ?? "B"}`;
}

function formatBitrate(kbps: number): string {
  return kbps >= 1000 ? `${(kbps / 1000).toFixed(1)} Mbps` : `${Math.round(kbps)} kbps`;
}

/** Part rows minus the facts its version already shows with the same value. */
function withoutRepeats(rows: readonly InfoRow[], shown: readonly InfoRow[]): readonly InfoRow[] {
  return rows.filter((row) => !shown.some((s) => s.label === row.label && s.value === row.value));
}

const streamTitle = (stream: Stream) =>
  stream.extendedDisplayTitle ??
  stream.displayTitle ??
  stream.title ??
  stream.codec?.toUpperCase() ??
  "Track";

const counted = (count: number, one: string) => `${count} ${one}${count === 1 ? "" : "s"}`;

/** What there is of a kind, in a few words: a film can have dozens of subtitles. */
export function tracksLine(streams: readonly Stream[]): string {
  const languages = new Set(streams.flatMap(({ language }) => language ?? []));
  return languages.size > 1
    ? counted(languages.size, "language")
    : counted(streams.length, "track");
}

function streamKind(streamType: number): string {
  if (streamType === 1) return "Video";
  if (streamType === 2) return "Audio";
  if (streamType === 3) return "Subtitle";
  return `Stream ${streamType}`;
}

function streamRows(stream: Stream): readonly InfoRow[] {
  const rows: InfoRow[] = [];
  if (stream.codec) rows.push({ label: "Codec", value: stream.codec.toUpperCase() });
  if (stream.width && stream.height)
    rows.push({ label: "Dimensions", value: `${stream.width}×${stream.height}` });
  if (stream.bitrate) rows.push({ label: "Bitrate", value: formatBitrate(stream.bitrate) });
  if (stream.frameRate)
    rows.push({ label: "Frame Rate", value: `${stream.frameRate.toFixed(3)} fps` });
  if (stream.bitDepth) rows.push({ label: "Bit Depth", value: `${stream.bitDepth}-bit` });
  if (stream.channels) rows.push({ label: "Channels", value: String(stream.channels) });
  if (stream.audioChannelLayout) rows.push({ label: "Layout", value: stream.audioChannelLayout });
  if (stream.samplingRate) rows.push({ label: "Sample Rate", value: `${stream.samplingRate} Hz` });
  if (stream.language) rows.push({ label: "Language", value: stream.language });
  if (stream.colorSpace) rows.push({ label: "Color Space", value: stream.colorSpace });
  if (stream.colorTrc) rows.push({ label: "Transfer", value: stream.colorTrc });
  if (stream.profile) rows.push({ label: "Profile", value: stream.profile });
  if (stream.forced) rows.push({ label: "Forced", value: "Yes" });
  if (stream.default) rows.push({ label: "Default", value: "Yes" });
  return rows;
}

/** List entries usually name no streams, so the dialog reads the whole item. */
export const loadMediaInfo = (client: WebClient, server: VerifiedServer, item: MediaItem) =>
  client.details(server, item.ratingKey);

export function MediaInfoDialog({
  client,
  server,
  item,
  open,
  onOpenChange,
}: MediaInfoDialogProps) {
  const [detailed, setDetailed] = useState<MediaItem | null>(item);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<Problem | null>(null);

  useEffect(() => {
    if (!open || !item) return;
    setDetailed(item);
    setError(null);
    const hasStreams = item.Media?.some((m) => m.Part.some((p) => (p.Stream?.length ?? 0) > 0));
    if (hasStreams) {
      setLoading(false);
      return;
    }
    let cancelled = false;
    setLoading(true);
    runResult(loadMediaInfo(client, server, item)).then((result) => {
      if (cancelled) return;
      setLoading(false);
      if (Result.isSuccess(result)) setDetailed(result.success);
      else setError(Problem.of(result.failure, { before: "Could not load the media info." }));
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, item, open]);

  const current = detailed ?? item;
  const versions = current?.Media ?? [];

  return (
    <Dialog open={open} onOpenChange={onOpenChange}>
      <DialogPopup className="max-h-[85vh] gap-0 overflow-hidden p-0 sm:max-w-2xl">
        <DialogHeader className="border-b p-6 pb-4">
          <DialogTitle>Get Info</DialogTitle>
          <DialogDescription className="pr-8 text-pretty">{current?.title ?? ""}</DialogDescription>
        </DialogHeader>

        <DialogPanel className="px-6 py-4 in-[[data-slot=dialog-popup]:has([data-slot=dialog-header])]:pt-4">
          {loading && versions.length === 0 ? (
            <div className="flex items-center justify-center py-10">
              <Spinner className="size-5" />
            </div>
          ) : error ? (
            <ProblemText problem={error} />
          ) : versions.length === 0 ? (
            <p className="text-muted-foreground text-sm">
              No media information is available for this item.
            </p>
          ) : (
            <div className="flex flex-col gap-6">
              {versions.map((version, vIndex) => {
                const versionRows: InfoRow[] = [];
                if (version.duration)
                  versionRows.push({ label: "Duration", value: Format.duration(version.duration) });
                if (version.bitrate)
                  versionRows.push({ label: "Bitrate", value: formatBitrate(version.bitrate) });
                if (version.width && version.height)
                  versionRows.push({
                    label: "Dimensions",
                    value: `${version.width}×${version.height}`,
                  });
                if (version.videoResolution)
                  versionRows.push({
                    label: "Resolution",
                    value: version.videoResolution.toUpperCase(),
                  });
                if (version.container)
                  versionRows.push({ label: "Container", value: version.container.toUpperCase() });
                if (version.videoCodec)
                  versionRows.push({
                    label: "Video Codec",
                    value: version.videoCodec.toUpperCase(),
                  });
                if (version.audioCodec)
                  versionRows.push({
                    label: "Audio Codec",
                    value: version.audioCodec.toUpperCase(),
                  });
                if (version.audioChannels)
                  versionRows.push({
                    label: "Audio Channels",
                    value: String(version.audioChannels),
                  });
                if (version.videoFrameRate)
                  versionRows.push({ label: "Frame Rate", value: version.videoFrameRate });

                return (
                  <section key={version.id ?? vIndex} className="flex flex-col gap-3">
                    <h3 className="text-sm font-semibold">
                      Media{versions.length > 1 ? ` ${vIndex + 1}` : ""}
                    </h3>
                    <InfoRows rows={versionRows} />

                    {version.Part.map((part, pIndex) => {
                      const partRows: InfoRow[] = [];
                      if (part.size)
                        partRows.push({ label: "Size", value: formatBytes(part.size) });
                      if (part.container)
                        partRows.push({
                          label: "Container",
                          value: part.container.toUpperCase(),
                        });
                      if (part.duration)
                        partRows.push({
                          label: "Duration",
                          value: Format.duration(part.duration),
                        });

                      return (
                        <div key={part.id ?? pIndex} className="flex flex-col gap-3">
                          {part.file ? (
                            <div className="flex items-start gap-2 text-sm">
                              <FileVideo className="text-muted-foreground mt-0.5 size-4 shrink-0" />
                              <span className="text-muted-foreground font-mono text-xs break-all">
                                {part.file}
                              </span>
                            </div>
                          ) : null}
                          <InfoRows rows={withoutRepeats(partRows, versionRows)} />

                          {part.Stream === undefined && loading ? (
                            <TracksComing />
                          ) : (
                            <Tracks streams={part.Stream ?? []} />
                          )}
                        </div>
                      );
                    })}
                  </section>
                );
              })}
            </div>
          )}
        </DialogPanel>
        {current ? <ViewXml client={client} server={server} ratingKey={current.ratingKey} /> : null}
      </DialogPopup>
    </Dialog>
  );
}

function StreamCard({ stream }: { readonly stream: Stream }) {
  return (
    <div className="bg-card flex flex-col gap-2 rounded-lg border p-3">
      <div className="flex items-center gap-2">
        <Badge variant="secondary">{streamKind(stream.streamType)}</Badge>
        <span className="text-sm font-medium">{streamTitle(stream)}</span>
      </div>
      <InfoRows rows={streamRows(stream)} />
    </div>
  );
}

const foldClass =
  "flex min-h-11 w-full items-center gap-3 px-3 text-left text-sm font-medium select-none";

/** Every track of one kind, behind one line. A single one needs no line. */
function FoldedTracks(props: { readonly name: string; readonly streams: readonly Stream[] }) {
  const { name, streams } = props;
  const [only] = streams;
  if (only === undefined) return null;
  if (streams.length === 1) return <StreamCard stream={only} />;
  return (
    <details className="group bg-card rounded-lg border">
      <summary
        className={cn(
          foldClass,
          "focus-visible:ring-ring cursor-pointer list-none rounded-lg outline-none focus-visible:ring-2 [&::-webkit-details-marker]:hidden",
        )}
      >
        {name}
        <span className="text-muted-foreground ml-auto font-normal">{tracksLine(streams)}</span>
        <ChevronDown
          aria-hidden="true"
          className="text-muted-foreground size-4 shrink-0 transition-transform group-open:rotate-180"
        />
      </summary>
      <ul className="divide-border/60 divide-y border-t px-3">
        {streams.map((stream) => (
          <li key={stream.id} className="flex flex-col gap-2 py-3">
            <span className="text-sm font-medium">{streamTitle(stream)}</span>
            <InfoRows rows={streamRows(stream)} />
          </li>
        ))}
      </ul>
    </details>
  );
}

function Tracks({ streams }: { readonly streams: readonly Stream[] }) {
  const of = (kind: number) => streams.filter(({ streamType }) => streamType === kind);
  return (
    <>
      {streams
        .filter(({ streamType }) => streamType !== 2 && streamType !== 3)
        .map((stream) => (
          <StreamCard key={`${stream.streamType}-${stream.id}`} stream={stream} />
        ))}
      <FoldedTracks name="Audio" streams={of(2)} />
      <FoldedTracks name="Subtitles" streams={of(3)} />
    </>
  );
}

/** The place of the tracks until the server has named them, so that nothing grows then. */
const TracksComing = () => (
  <div aria-busy="true" className="flex flex-col gap-3">
    <span role="status" className="sr-only">
      Loading the tracks
    </span>
    <Skeleton className="h-31 rounded-lg sm:h-24" />
    <Skeleton className="h-11 rounded-lg" />
    <Skeleton className="h-11 rounded-lg" />
  </div>
);

/**
 * The server's XML in a new tab. Fetched with the dialog, because the server's token travels in a
 * header and never in a link.
 */
function ViewXml(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly ratingKey: string;
}) {
  const { client, server, ratingKey } = props;
  const [url, setUrl] = useState<string>();
  const [problem, setProblem] = useState<Problem>();
  /** The tab of somebody who pressed before it was there. A browser only opens one for a press. */
  const [waiting, setWaiting] = useState<Window>();
  useEffect(() => {
    if (waiting === undefined || (url === undefined && problem === undefined)) return;
    if (url === undefined) waiting.close();
    else waiting.location.replace(url);
    setWaiting(undefined);
  }, [waiting, url, problem]);
  useEffect(() => {
    let live = true;
    let made: string | undefined;
    setUrl(undefined);
    setProblem(undefined);
    void runResult(client.xml(server, ratingKey)).then((result) => {
      if (!live) return;
      if (Result.isFailure(result))
        return setProblem(Problem.of(result.failure, { before: "The XML did not come." }));
      // As text: the page's security policy reaches a browser's own XML view and leaves it bare.
      made = URL.createObjectURL(
        new Blob([Xml.indented(result.success)], { type: "text/plain;charset=utf-8" }),
      );
      setUrl(made);
    });
    return () => {
      live = false;
      if (made !== undefined) URL.revokeObjectURL(made);
    };
  }, [client, server, ratingKey]);
  const words = (
    <>
      <ExternalLink />
      View XML
    </>
  );
  return (
    <DialogFooter>
      {problem !== undefined ? (
        <ProblemText problem={problem} />
      ) : url === undefined ? (
        <Button
          variant="outline"
          size="sm"
          loading={waiting !== undefined}
          onClick={() => setWaiting(window.open("", "_blank") ?? undefined)}
        >
          {words}
        </Button>
      ) : (
        <Button
          variant="outline"
          size="sm"
          render={<a href={url} target="_blank" rel="noreferrer" aria-label="View XML" />}
        >
          {words}
        </Button>
      )}
    </DialogFooter>
  );
}

function InfoRows({ rows }: { readonly rows: readonly InfoRow[] }) {
  if (rows.length === 0) return null;
  return (
    <dl className="grid grid-cols-2 gap-x-4 gap-y-2 text-sm sm:grid-cols-3">
      {rows.map((row) => (
        <div key={row.label} className="flex flex-col">
          <dt className="text-muted-foreground text-xs">{row.label}</dt>
          <dd className="font-medium break-words">{row.value}</dd>
        </div>
      ))}
    </dl>
  );
}
