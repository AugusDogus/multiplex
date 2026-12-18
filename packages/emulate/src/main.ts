import { startEmulator } from "./index";
const server = startEmulator();
console.log(`Multiplex emulator listening on ${server.url}`);
