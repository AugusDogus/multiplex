import { makeCompanion } from "../apps/companion/src/index";
import { run } from "./viewer";

const operatorKey = "0123456789abcdef0123456789abcdef";
const authHeader = `Bearer ${operatorKey}`;

let server: ReturnType<typeof Bun.serve> | null = null;
let baseUrl = "";

function readTicket(value: unknown): string {
  if (typeof value === "object" && value !== null) {
    const ticket = Reflect.get(value, "ticket");
    if (typeof ticket === "string" && ticket.length > 0) return ticket;
  }
  throw new Error("missing ticket");
}

export async function start(): Promise<string> {
  if (server) return `${baseUrl}/health`;
  process.env.COMPANION_OPERATOR_KEY = operatorKey;
  process.env.COMPANION_PUBLIC_ORIGIN = "https://multiplex.gg";
  process.env.COMPANION_WEB_ORIGIN = "https://app.multiplex.gg";
  const companion = await run(makeCompanion);
  server = Bun.serve({
    hostname: "127.0.0.1",
    port: 0,
    fetch: companion.fetch,
  });
  baseUrl = server.url.origin;
  return `${baseUrl}/health`;
}

async function issueAndRedeem(index: number): Promise<number> {
  const roomId = `room-${index % 8}`;
  const issued = await fetch(`${baseUrl}/api/guest/tickets`, {
    method: "POST",
    headers: { "content-type": "application/json", authorization: authHeader },
    body: JSON.stringify({
      roomId,
      serverId: "pms-local",
      ratingKey: "101",
      guestLabel: `Guest ${index}`,
      maxUses: 2,
      ttlSeconds: 300,
    }),
  });
  if (!issued.ok) throw new Error(`ticket issue failed: ${issued.status}`);
  const ticket = readTicket(await issued.json());
  const verified = await Promise.all([
    fetch(`${baseUrl}/api/guest/verify`, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ ticket }),
    }),
    fetch(`${baseUrl}/api/guest/verify`, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ ticket }),
    }),
  ]);
  for (const res of verified) {
    if (!res.ok) throw new Error(`ticket verify failed: ${res.status}`);
  }
  return verified.length;
}

async function registerAndRender(index: number): Promise<number> {
  const roomId = `room-${index % 8}`;
  const reg = await fetch(`${baseUrl}/api/rooms/preview`, {
    method: "POST",
    headers: { "content-type": "application/json", authorization: authHeader },
    body: JSON.stringify({
      roomId,
      title: `Film ${index}`,
      roomName: "Theater",
      hostName: "Alex",
      participantCount: 4,
    }),
  });
  if (!reg.ok) throw new Error(`preview register failed: ${reg.status}`);
  const svg = await fetch(`${baseUrl}/og/${roomId}.svg`);
  if (!svg.ok) throw new Error(`og card render failed: ${svg.status}`);
  await svg.text();
  return 1;
}

export async function burst(): Promise<{ readonly tickets: number; readonly cards: number }> {
  const indices = Array.from({ length: 40 }, (_, i) => i);
  const [ticketCounts, cardCounts] = await Promise.all([
    Promise.all(indices.map(issueAndRedeem)),
    Promise.all(indices.map(registerAndRender)),
  ]);
  return {
    tickets: ticketCounts.reduce((a, b) => a + b, 0),
    cards: cardCounts.reduce((a, b) => a + b, 0),
  };
}

export async function stop(): Promise<void> {
  if (!server) return;
  await server.stop(true);
  server = null;
}
