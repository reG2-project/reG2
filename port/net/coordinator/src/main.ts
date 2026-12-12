#!/usr/bin/env node
// reG2 coordinator: lists public games and checks players can reach them. See README.md.
import { parseConfig } from './config.ts';
import { startCoordinator } from './coordinator.ts';
import { makeLogger } from './log.ts';

const cfg = parseConfig(process.argv.slice(2));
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
