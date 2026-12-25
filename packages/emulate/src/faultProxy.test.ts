import { afterEach, expect, test } from "bun:test";
import { Result } from "effect";
import { type FaultProxy, startFaultProxy } from "./faultProxy";

type Wire = Bun.Socket<undefined>;

const cleanups: (() => void)[] = [];
afterEach(() => {
  for (const cleanup of cleanups.splice(0)) cleanup();
});

/** A TCP target that echoes, or answers its first chunk with `reply`, and counts what it saw. */
function target(reply?: Uint8Array) {
  const seen = { bytes: 0, closes: 0 };
  const server = Bun.listen<undefined>({
    hostname: "127.0.0.1",
    port: 0,
    socket: {
      data(socket, chunk) {
        seen.bytes += chunk.byteLength;
        if (reply) socket.end(reply);
        else socket.write(chunk);
      },
      close: () => {
        seen.closes += 1;
      },
    },
  });
  cleanups.push(() => server.stop(true));
  return { port: server.port, seen };
}

function proxyTo(port: number) {
  const proxy = startFaultProxy({ targetHost: "127.0.0.1", targetPort: port, seed: 7 });
  cleanups.push(() => proxy.stop());
  return proxy;
}

/** A raw TCP client through the proxy, collecting bytes and whether the proxy closed it. */
async function dial(proxy: FaultProxy) {
  const got = { bytes: new Uint8Array(0), closed: false };
  let notify = Promise.withResolvers<void>();
  const wake = () => {
    notify.resolve();
    notify = Promise.withResolvers<void>();
  };
  const socket: Wire = await Bun.connect<undefined>({
    hostname: "127.0.0.1",
    port: proxy.port,
    socket: {
      data(_, chunk) {
        const merged = new Uint8Array(got.bytes.byteLength + chunk.byteLength);
        merged.set(got.bytes);
        merged.set(chunk, got.bytes.byteLength);
        got.bytes = merged;
        wake();
      },
      close() {
        got.closed = true;
        wake();
      },
    },
  });
  cleanups.push(() => socket.terminate());
  /** Wait until `done` holds, or fail after `timeoutMs` as a client-side timeout would. */
  async function until(done: () => boolean, timeoutMs: number) {
    const deadline = Date.now() + timeoutMs;
    while (!done()) {
      const left = deadline - Date.now();
      if (left <= 0) return false;
      // oxlint-disable-next-line no-await-in-loop
      await Promise.race([notify.promise, Bun.sleep(left)]);
    }
    return true;
  }
  return { socket, got, until };
}

const text = (bytes: Uint8Array) => new TextDecoder().decode(bytes);

test("clean traffic passes through unchanged", async () => {
  const echo = target();
  const proxy = proxyTo(echo.port);
  const client = await dial(proxy);
  client.socket.write("hello");
  expect(await client.until(() => client.got.bytes.byteLength === 5, 1000)).toBe(true);
  expect(text(client.got.bytes)).toBe("hello");
  expect(proxy.stats()).toMatchObject({
    accepted: 1,
    active: 1,
    forwarded: { outbound: 5, inbound: 5 },
  });
});

test("a blackhole swallows bytes both ways and sends no FIN or RST until the client times out", async () => {
  const echo = target();
  const proxy = proxyTo(echo.port);
  const client = await dial(proxy);
  expect(Result.isSuccess(proxy.setFault({ blackhole: true }))).toBe(true);
  client.socket.write("anyone there?");
  const answered = await client.until(
    () => client.got.bytes.byteLength > 0 || client.got.closed,
    250,
  );
  expect(answered).toBe(false);
  expect(client.got.closed).toBe(false);
  expect(echo.seen).toEqual({ bytes: 0, closes: 0 });
  expect(proxy.stats()).toMatchObject({ active: 1, resets: 0, dropped: { outbound: 13 } });
  // The client gives up; its close is held back too, so the target still sees a live link.
  client.socket.end();
  await Bun.sleep(50);
  expect(echo.seen.closes).toBe(0);
  expect(proxy.stats().active).toBe(1);
  // Lifting the blackhole lets the held close through.
  proxy.clearFault();
  await Bun.sleep(50);
  expect(echo.seen.closes).toBe(1);
  expect(proxy.stats().active).toBe(0);
});

test("clearFault restores clean traffic on the same connection", async () => {
  const echo = target();
  const proxy = proxyTo(echo.port);
  const client = await dial(proxy);
  proxy.setFault({ dropOutbound: true });
  client.socket.write("lost");
  expect(await client.until(() => client.got.bytes.byteLength > 0, 100)).toBe(false);
  proxy.clearFault();
  client.socket.write("found");
  expect(await client.until(() => client.got.bytes.byteLength === 5, 1000)).toBe(true);
  expect(text(client.got.bytes)).toBe("found");
  expect(proxy.stats().dropped).toEqual({ outbound: 4, inbound: 0 });
});

test("dropInbound delivers requests but swallows replies", async () => {
  const echo = target();
  const proxy = proxyTo(echo.port);
  const client = await dial(proxy);
  proxy.setFault({ dropInbound: true });
  client.socket.write("ping");
  expect(await client.until(() => client.got.bytes.byteLength > 0, 100)).toBe(false);
  expect(echo.seen.bytes).toBe(4);
  expect(proxy.stats().dropped).toEqual({ outbound: 0, inbound: 4 });
});

test("truncateAfterBytes closes the connection mid-stream after exactly N bytes", async () => {
  const segment = new Uint8Array(10_000).fill(7);
  const media = target(segment);
  const proxy = proxyTo(media.port);
  proxy.setFault({ truncateAfterBytes: 1000 });
  const client = await dial(proxy);
  client.socket.write("GET /segment");
  expect(await client.until(() => client.got.closed, 1000)).toBe(true);
  expect(client.got.bytes.byteLength).toBe(1000);
  expect(proxy.stats()).toMatchObject({ truncated: 1, forwarded: { inbound: 1000 } });
});

test("delay and jitter hold every chunk back without reordering it", async () => {
  const echo = target();
  const proxy = proxyTo(echo.port);
  const client = await dial(proxy);
  proxy.setFault({ delayMs: 60, jitterMs: 20 });
  const started = Date.now();
  const parts = Array.from({ length: 20 }, (_, i) => `${i},`);
  for (const part of parts) client.socket.write(part);
  const expected = parts.join("");
  expect(await client.until(() => client.got.bytes.byteLength === expected.length, 2000)).toBe(
    true,
  );
  // Both directions are delayed by at least `delayMs`.
  expect(Date.now() - started).toBeGreaterThanOrEqual(118);
  expect(text(client.got.bytes)).toBe(expected);
});

test("resetAll destroys live connections", async () => {
  const echo = target();
  const proxy = proxyTo(echo.port);
  const client = await dial(proxy);
  client.socket.write("x");
  expect(await client.until(() => client.got.bytes.byteLength === 1, 1000)).toBe(true);
  proxy.resetAll();
  expect(await client.until(() => client.got.closed, 1000)).toBe(true);
  expect(proxy.stats()).toMatchObject({ active: 0, resets: 1 });
});

test("a reset before the target connects leaves no socket open on the target", async () => {
  const echo = target();
  const proxy = proxyTo(echo.port);
  const dialing = dial(proxy);
  while (proxy.stats().accepted === 0) {
    // Yield one loop turn at a time: the reset must land before the target connection settles.
    // oxlint-disable-next-line no-await-in-loop
    await new Promise((resolve) => setImmediate(resolve));
  }
  proxy.resetAll();
  await dialing;
  await Bun.sleep(100);
  expect(echo.seen.closes).toBe(1);
});

test("an invalid profile is refused and the previous one stays active", () => {
  const proxy = proxyTo(1);
  proxy.setFault({ delayMs: 5 });
  const refused = proxy.setFault({ delayMs: -1 });
  expect(Result.isFailure(refused)).toBe(true);
  expect(proxy.fault()).toEqual({ delayMs: 5 });
});
