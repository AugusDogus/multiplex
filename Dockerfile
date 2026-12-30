# Build and serve the client-direct @multiplex/web SPA.
FROM docker.io/oven/bun:1.4.4-alpine AS builder
WORKDIR /repo

COPY package.json bun.lock tsconfig.base.json ./
COPY apps/cli/package.json apps/cli/
COPY apps/companion/package.json apps/companion/
COPY apps/web/package.json apps/web/
COPY packages/capability/package.json packages/capability/
COPY packages/emulate/package.json packages/emulate/
COPY packages/tear/package.json packages/tear/
COPY packages/tokens/package.json packages/tokens/

RUN bun install --frozen-lockfile

COPY spec/tokens/ spec/tokens/
COPY packages/tokens/ packages/tokens/
COPY apps/web/ apps/web/

# Railway sets these. A pull request's build names its own address in its link previews.
ARG RAILWAY_ENVIRONMENT_NAME
ARG RAILWAY_PUBLIC_DOMAIN
RUN bun --filter @multiplex/web build
RUN bun build apps/web/serve.ts --target=bun --outfile=/out/serve.js

FROM docker.io/oven/bun:1.4.4-alpine AS runner
WORKDIR /app

COPY --from=builder /out/serve.js /app/serve.js
COPY --from=builder /repo/apps/web/dist /app/dist

ENV HOST=:: PORT=3000
EXPOSE 3000
USER bun

ENTRYPOINT ["bun", "/app/serve.js"]
