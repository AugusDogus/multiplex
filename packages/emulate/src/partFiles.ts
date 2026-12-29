/** The files of a library, sent as a real server sends them. */

const pieceBytes = 4096;
/** Between two pieces, unless a test asks for a longer pause. */
const pauseMs = 10;

/**
 * A real PMS ends every file it is sending to an account when that account reports `stopped`, for
 * whatever title and from whatever client, before it answers the report. Measured with 4 downloads
 * of 4 cut. Files opened after the answer are left alone, and `paused` ends nothing.
 *
 * The fixtures are too small to be caught on their way, so they go out in pieces when the request
 * asks for bytes from 0, as browsers do, or when a test sets `pieceMs`. Bun sends those without a
 * `Content-Length`; `Content-Range` still names the size.
 */
export function partFiles() {
  const sending = new Map<number, Set<() => void>>();

  function inPieces(bytes: Uint8Array, account: number, everyMs: number) {
    const cuts = sending.get(account) ?? new Set();
    sending.set(account, cuts);
    let timer: ReturnType<typeof setInterval> | undefined;
    let cut: (() => void) | undefined;
    const end = () => {
      clearInterval(timer);
      if (cut) cuts.delete(cut);
    };
    return new ReadableStream<Uint8Array>({
      start(controller) {
        let at = 0;
        const send = () => {
          controller.enqueue(bytes.subarray(at, at + pieceBytes));
          at += pieceBytes;
          if (at < bytes.length) return;
          end();
          controller.close();
        };
        cut = () => {
          end();
          // Given a reason, Bun would print it as a fault of the server.
          controller.error();
        };
        cuts.add(cut);
        timer = setInterval(send, everyMs);
        send();
      },
      cancel: end,
    });
  }

  return {
    /**
     * Breaks off what is being sent to this account. The report took a real server a moment, and a
     * file opened in that moment was cut too.
     */
    cutOff: async (account: number) => {
      await Bun.sleep(2 * pauseMs);
      for (const cut of sending.get(account) ?? []) cut();
    },

    answer: async (
      file: Blob,
      request: {
        readonly account: number;
        readonly range: string | null;
        readonly pieceMs?: number;
      },
    ) => {
      const bytes = await file.bytes();
      const headers = { "Content-Type": "audio/mpeg", "Accept-Ranges": "bytes" };
      const [, from, to] = /^bytes=(\d+)-(\d*)$/.exec(request.range ?? "") ?? [];
      const start = Number(from ?? 0);
      if (start >= bytes.length)
        return new Response(null, {
          status: 416,
          headers: { ...headers, "Content-Range": `bytes */${bytes.length}` },
        });
      const asked = bytes.subarray(start, to ? Number(to) + 1 : undefined);
      const everyMs = request.pieceMs ?? (from !== undefined && start === 0 ? pauseMs : undefined);
      const body = everyMs === undefined ? asked : inPieces(asked, request.account, everyMs);
      if (from === undefined) return new Response(body, { headers });
      const range = `bytes ${start}-${start + asked.length - 1}/${bytes.length}`;
      return new Response(body, { status: 206, headers: { ...headers, "Content-Range": range } });
    },
  };
}
