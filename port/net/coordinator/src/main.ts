#!/usr/bin/env node
// reG2 coordinator: lists public games and checks players can reach them. See README.md.
import { parseConfig, USAGE } from './config.ts';
import { startCoordinator } from './coordinator.ts';
import { makeLogger } from './log.ts';

let cfg;
try {
  cfg = parseConfig(process.argv.slice(2));
} catch (error) {
  console.error(`${(error as Error).message}\n${USAGE}`);
  process.exit(2);
}
// undefined: --help.
if (!cfg) {
  console.log(USAGE);
  process.exit(0);
}

const log = makeLogger();

const coordinator = await startCoordinator(cfg, log);
log.info(`coordinator: UDP ${coordinator.udpPort}, probes from ${coordinator.probePort}, HTTP ${coordinator.httpUrl}`);
// systemd stops with SIGTERM: close the sockets and write the last log lines before exiting.
for (const signal of ['SIGINT', 'SIGTERM'] as const) {
  process.once(signal, async () => {
    await coordinator.close();
    log.flush();
    process.exit(0);
  });
}
