# Build from the repository root.
FROM docker.io/oven/bun:1.4.4-alpine AS build
WORKDIR /repo
COPY package.json bun.lock ./
COPY apps/companion/package.json apps/companion/
COPY apps/cli/package.json apps/cli/
COPY apps/web/package.json apps/web/
COPY packages/capability/package.json packages/capability/
COPY packages/emulate/package.json packages/emulate/
COPY packages/tear/package.json packages/tear/
COPY packages/tokens/package.json packages/tokens/
RUN bun ci --production --filter @multiplex/companion
COPY packages/capability/src packages/capability/src
COPY apps/companion/src apps/companion/src
COPY spec/tokens/multiplex.tokens.json spec/tokens/
RUN bun build apps/companion/src/main.ts --target=bun --outfile=/out/main.js

FROM docker.io/oven/bun:1.4.4-alpine
WORKDIR /app/apps/companion/src
COPY --from=build /out/main.js ./
COPY apps/companion/src/room.css apps/companion/src/watch-together.png ./
COPY packages/tokens/generated/multiplex.css /app/packages/tokens/generated/multiplex.css
ENV HOST=0.0.0.0 PORT=32403
EXPOSE 32403
USER bun
ENTRYPOINT ["bun", "main.js"]
