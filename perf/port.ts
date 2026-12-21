export function port() {
  const value = Number(Bun.argv[2]);
  if (!Number.isInteger(value) || value < 1 || value > 65535) {
    throw new Error("Pass the loopback port allocated by Strobe as the first argument.");
  }
  return value;
}
