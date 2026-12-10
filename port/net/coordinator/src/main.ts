// reG2 coordinator: lists public games and checks players can reach them. See README.md.
import pino from 'pino';
import { parseConfig, USAGE } from './config.ts';
import { startCoordinator } from './coordinator.ts';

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

// Asynchronous with a bounded buffer: a stuck journald drops lines instead of stopping the coordinator.
const log = pino({ base: undefined }, pino.destination({ dest: 1, sync: false, maxLength: 1 << 20 }));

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
