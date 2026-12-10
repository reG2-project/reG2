#!/usr/bin/env node
// reG2 coordinator: lists public games and checks players can reach them. See README.md.
import { parseConfig, USAGE } from './config.ts';
import { startCoordinator } from './coordinator.ts';
import { makeLogger } from './log.ts';

let cfg;
try {
  cfg = parseConfig(process.argv.slice(2));
} catch (e) {
  console.error(`${(e as Error).message}\n${USAGE}`);
  process.exit(2);
}
if (!cfg) {
  console.log(USAGE);
  process.exit(0);
}

const log = makeLogger();

const c = await startCoordinator(cfg, log);
log.info(`coordinator: UDP ${c.udpPort}, probes from ${c.probePort}, HTTP ${c.httpUrl}`);
process.on('SIGHUP', () => c.reloadDeny());
for (const sig of ['SIGINT', 'SIGTERM'] as const) {
  process.once(sig, async () => {
    await c.close();
    log.flush();
    process.exit(0);
  });
}
