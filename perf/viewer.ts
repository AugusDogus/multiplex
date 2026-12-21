import { runResult } from "../apps/web/src/app/run";
import { Auth } from "../apps/web/src/client/auth";
import { ClientIdentity, Endpoints } from "../apps/web/src/client/config";
import { createWebClient } from "../apps/web/src/client/index";

// A failed client operation must fail the Strobe case.
export async function run<A, E>(operation: Parameters<typeof runResult<A, E>>[0]) {
  const result = await runResult(operation);
  if ("failure" in result) throw result.failure;
  return result.success;
}

export async function signIn(origin: string, name: string) {
  const endpoints = Endpoints.emulator(origin);
  const identity = ClientIdentity.make(name);
  const client = createWebClient({ endpoints, identity });
  const pin = await run(client.createPin());
  await run(Auth.approveOnEmulator(endpoints, identity, pin.id));
  const session = await run(client.signIn(await run(client.waitForToken(pin.id))));
  return { client, session };
}
