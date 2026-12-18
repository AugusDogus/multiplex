import { Result, Schema as S } from "effect";
import { dispatch, type Registry } from "./registry";

const content = (schema: unknown) => ({ "application/json": { schema } });
function openapi({ capabilities }: Registry) {
  return {
    openapi: "3.1.0",
    info: { title: "Multiplex", version: "2.0.0" },
    paths: Object.fromEntries(
      capabilities.map((c) => [
        `/capabilities/${c.name}`,
        {
          post: {
            operationId: c.name,
            description: c.description,
            requestBody: { required: true, content: content(c.inputSchema) },
            responses: {
              200: { description: "Success", content: content(c.outputSchema) },
              400: { description: "Invalid input" },
              422: {
                description: "Capability failed",
                content: content({ type: "object", properties: { detail: c.errorSchema } }),
              },
              500: { description: "Contract violation" },
            },
          },
        },
      ]),
    ),
  };
}
const parse = S.decodeUnknownResult(S.fromJsonString(S.Json));
export function toHttpHandler(registry: Registry) {
  return async (request: Request) => {
    const path = new URL(request.url).pathname;
    if (request.method === "GET" && path === "/openapi.json")
      return Response.json(openapi(registry));
    if (request.method === "GET" && path === "/capabilities")
      return Response.json(registry.capabilities);
    const name = /^\/capabilities\/([^/]+)$/.exec(path)?.[1];
    if (!name || request.method !== "POST")
      return Response.json({ message: "Unknown route" }, { status: 404 });
    const body = parse(await request.text());
    if (Result.isFailure(body))
      return Response.json({ message: "Expected JSON body" }, { status: 400 });
    const result = await dispatch(registry, name, body.success);
    if (Result.isSuccess(result)) return Response.json(result.success);
    const status = {
      NotFound: 404,
      InvalidInput: 400,
      InvalidError: 500,
      InvalidOutput: 500,
      CapabilityFailed: 422,
    }[result.failure.kind];
    return Response.json(result.failure, { status });
  };
}
