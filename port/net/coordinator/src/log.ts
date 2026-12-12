import pino from 'pino';

// JSON lines on stdout (journald under systemd). Asynchronous with a bounded buffer: a stuck journald drops lines
// instead of stopping the coordinator.
export function makeLogger() {
  return pino({ base: undefined }, pino.destination({ dest: 1, sync: false, maxLength: 1 << 20 }));
}
