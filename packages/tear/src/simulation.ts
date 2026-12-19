import { createVirtualClock } from "@anomaly/tear/host/system";
import { ChoiceRng } from "@anomaly/tear/pbt";

export function simulation(seed: number) {
  const clock = createVirtualClock(0n);
  const rng = new ChoiceRng(BigInt(seed));
  const now = () => Number(clock.nowNs() / 1_000_000n);
  const tasks: { time: number; run: () => void }[] = [];
  const failures: string[] = [];

  return {
    now,
    failures,
    draw: (bound: number) => Number(rng.below(BigInt(bound))),
    check(ok: boolean, reason: string) {
      if (ok === false) failures.push(`seed ${seed} at ${now()}ms: ${reason}`);
    },
    // Handlers can enqueue deliveries. Preserve send order for ties.
    at(time: number, run: () => void) {
      const index = tasks.findLastIndex((task) => task.time <= time);
      tasks.splice(index + 1, 0, { time, run });
    },
    drain() {
      for (let task = tasks.shift(); task; task = tasks.shift()) {
        clock.setNowNs(BigInt(task.time) * 1_000_000n);
        task.run();
      }
    },
  };
}
