/**
 * The reports that a title has stopped, until the server answers them.
 *
 * PMS ends every file it is sending to the viewer when it hears that something stopped, also the
 * file of what plays next. Opened too early, that one breaks off before it has begun.
 */
const pending = new Set<Promise<unknown>>();

/** A server that does not answer must not keep the next title from starting. */
const patienceMs = 1_500;

export const Farewells = {
  add: (report: Promise<unknown>) => {
    pending.add(report);
    const done = () => pending.delete(report);
    void report.then(done, done);
  },

  /** Resolves once a file can be opened, or is `undefined` when it can be right now. */
  settled: (): Promise<unknown> | undefined =>
    pending.size === 0
      ? undefined
      : Promise.race([
          Promise.allSettled(pending),
          new Promise((resolve) => setTimeout(resolve, patienceMs)),
        ]),
} as const;
