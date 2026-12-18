import { toCli, toHttpHandler, toMcpServer } from "@multiplex/capability";
import { capabilities } from "./index";

const registry = capabilities();
const argv = process.argv.slice(2);
if (argv[0] === "--") argv.shift();
switch (argv[0]) {
  case "serve-http": {
    const server = Bun.serve({
      hostname: "127.0.0.1",
      port: 32402,
      fetch: toHttpHandler(registry),
    });
    console.log(`Multiplex capabilities listening on ${server.url}`);
    break;
  }
  case "mcp":
    await toMcpServer(registry).stdio();
    break;
  default: {
    const { exitCode, stdout } = await toCli(registry)(argv);
    console.log(stdout);
    if ((!argv.length || argv.includes("--help")) && !argv.includes("--json"))
      console.log("serve-http  Serve the HTTP API on 127.0.0.1:32402\nmcp  Run MCP over stdio");
    process.exitCode = exitCode;
  }
}
