import { bench, cli } from "@hona/strobe";
import { $ } from "bun";

export default bench({
  targets: { core: cli("./perf/build/drawlist") },
  async setup({ root }) {
    // Build the variant's own core outside the measured command.
    const compiler = Bun.which("cc") ?? Bun.which("clang") ?? Bun.which("gcc");
    if (!compiler)
      throw new Error("Install a C11 compiler (cc, clang or gcc) to benchmark mpx-core.");
    await $`mkdir -p perf/build`.cwd(root);
    await $`${compiler} -std=c11 -O2 -Wall -Wextra -Werror -Ipackages/mpx-core/include perf/drawlist.c packages/mpx-core/src/*.c -lm -o perf/build/drawlist`.cwd(
      root,
    );
  },
  cases: {
    drawlist: {
      primary: "cpu.work",
      metrics: ["run.duration", "memory.peak"],
      run: (ctx) => ctx.exec(),
    },
  },
});
