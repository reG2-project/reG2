import pino from 'pino';

// Asynchronous with a bounded buffer: a stuck journald drops lines instead of stopping the coordinator.
export function makeLogger(fd = 1, maxLength = 1 << 20) {
  return pino({ base: undefined }, pino.destination({ dest: fd, sync: false, maxLength }));
}
