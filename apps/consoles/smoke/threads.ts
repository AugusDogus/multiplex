// Says what every thread of a frozen console was doing, by function name.
// Usage: bun threads.ts <app.elf> <memory.gz | console.log>
// GameCube and Wii: the memory smoke-dolphin.sh saves when a check fails.
// Dreamcast: the MPX_STUCK lines its watchdog logs (dreamcast/main.c).
const [elfPath = "", from = ""] = process.argv.slice(2);

const elf = Buffer.from(await Bun.file(elfPath).arrayBuffer());
const big = elf[5] === 2;
const u32 = (b: Buffer, at: number) => (big ? b.readUInt32BE(at) : b.readUInt32LE(at));
const u16 = (b: Buffer, at: number) => (big ? b.readUInt16BE(at) : b.readUInt16LE(at));

type Symbol = { name: string; at: number; size: number };
const symbols: Symbol[] = [];
const sections = u32(elf, 32);
for (let i = 0; i < u16(elf, 48); i++) {
  const table = sections + i * 40;
  if (u32(elf, table + 4) !== 2) continue; // SHT_SYMTAB
  const names = u32(elf, sections + u32(elf, table + 24) * 40 + 16);
  const start = u32(elf, table + 16);
  for (let at = start; at < start + u32(elf, table + 20); at += 16) {
    const name = names + u32(elf, at);
    symbols.push({
      name: elf.toString("latin1", name, elf.indexOf(0, name)),
      at: u32(elf, at + 4),
      size: u32(elf, at + 8),
    });
  }
}
const functions = symbols.filter((s) => s.size > 0).toSorted((a, b) => a.at - b.at);
const address = (name: string) => symbols.find((s) => s.name === name)?.at ?? 0;

/** The function an address is in, or nothing if it is not code or data. */
function named(at: number) {
  const s = functions.findLast((f) => f.at <= at);
  return s && at < s.at + s.size ? `${s.name}+0x${(at - s.at).toString(16)}` : undefined;
}
const shown = (at: number) => named(at) ?? `0x${at.toString(16)}`;

/** Where Dolphin keeps it: 32 MB for MEM1, 256 KB of cache, then the Wii's MEM2. */
function offset(at: number) {
  if (at >= 0x80000000 && at < 0x81800000) return at - 0x80000000;
  return at >= 0x90000000 && at < 0x94000000 ? at - 0x90000000 + 0x2040000 : -1;
}

/** libogc's threads (KThread in tuxedo/thread.h), from the emulator's memory. */
function gxThreads(memory: Buffer) {
  const word = (at: number) => {
    const o = offset(at);
    return o < 0 || o + 4 > memory.length ? 0 : memory.readUInt32BE(o);
  };
  const states = ["not started", "finished", "ready to run", "waiting", "waiting for a mutex"];
  for (let t = word(address("s_firstThread")); t !== 0; t = word(t + 0x2c0)) {
    console.log(
      `\n${named(t)?.replace("+0x0", "") ?? "a thread"}: ${states[word(t + 0x2c4) >>> 16]}`,
    );
    console.log(`  ${shown(word(t))}`);
    let frame = word(t + 0x1c);
    for (let depth = 0; depth < 40; depth++) {
      const next = word(frame);
      if (offset(next) < 0) break;
      console.log(`  ${shown(word(next + 4))}`);
      frame = next;
    }
  }
}

if (from.endsWith(".gz")) {
  gxThreads(Buffer.from(Bun.gunzipSync(await Bun.file(from).arrayBuffer())));
} else {
  // Every word on the stack that is an address of code: callers, and leftovers.
  const lines = (await Bun.file(from).text()).split("\n").filter((l) => l.includes("MPX_STUCK"));
  for (const line of lines)
    console.log(
      line.trim().replaceAll(/\b8c[0-9a-f]{6}\b/g, (at) => `\n  ${shown(parseInt(at, 16))}`),
    );
}
