import { parseArgs } from 'node:util';
import ms from 'ms';

export interface Config {
  udp: HostPort;
  probe: HostPort;
  http: HostPort;
  heartbeatS: number;
  ttlMs: number;
  probeIntervalMs: number;
  maxPerIp: number;
  maxListings: number;
}

export interface HostPort {
  host: string; // '' for every address
  port: number;
}

export const USAGE = `reg2-coordinator [options]
  --udp ADDR             heartbeats                          (:27900)
  --probe ADDR           probes are sent from here, another port or better another IP of the host   (:0)
  --http ADDR            GET /servers, for nginx in front    (127.0.0.1:27900)
  --heartbeat DUR        heartbeat interval asked of servers, whole seconds from 1s to 120s   (10s)
  --ttl DUR              a listing without a heartbeat for this long goes   (35s)
  --probe-interval DUR   time between probes of a listing    (30s)
  --max-per-ip N         listings per IP                     (4)
  --max-listings N       listings in all                     (500)`;

const options = {
  udp: { type: 'string', default: ':27900' },
  probe: { type: 'string', default: ':0' },
  http: { type: 'string', default: '127.0.0.1:27900' },
  heartbeat: { type: 'string', default: '10s' },
  ttl: { type: 'string', default: '35s' },
  'probe-interval': { type: 'string', default: '30s' },
  'max-per-ip': { type: 'string', default: '4' },
  'max-listings': { type: 'string', default: '500' },
  help: { type: 'boolean', short: 'h' },
} as const;

// "host:port", "[ipv6]:port" or ":port" (every address).
export function parseHostPort(text: string): HostPort {
  const match = /^(?:\[([^\]]+)\]|([^:]*)):(\d+)$/.exec(text);
  const port = Number(match?.[3]);
  if (!match || port > 65535) throw new Error(`${text}: not host:port`);
  return { host: match[1] ?? match[2], port };
}

function duration(name: string, text: string): number {
  const milliseconds = ms(text as ms.StringValue);
  if (!Number.isFinite(milliseconds) || milliseconds <= 0) throw new Error(`--${name} ${text}: not a duration such as 10s`);
  return milliseconds;
}

function count(name: string, text: string): number {
  if (!/^\d+$/.test(text) || Number(text) < 1) throw new Error(`--${name} ${text}: not a positive number`);
  return Number(text);
}

// Throws on a bad option; undefined for --help.
export function parseConfig(argv: string[]): Config | undefined {
  const { values } = parseArgs({ args: argv, options, strict: true, allowPositionals: false });
  if (values.help) return undefined;
  const heartbeat = duration('heartbeat', values.heartbeat);
  // The ack gives the interval in whole seconds in one byte, and servers take 1 to 120.
  if (heartbeat % 1000 !== 0 || heartbeat > 120_000) throw new Error(`--heartbeat ${values.heartbeat}: whole seconds from 1s to 120s`);
  const ttlMs = duration('ttl', values.ttl);
  if (ttlMs <= heartbeat) throw new Error(`--ttl ${values.ttl}: longer than the heartbeat interval`);
  return {
    udp: parseHostPort(values.udp),
    probe: parseHostPort(values.probe),
    http: parseHostPort(values.http),
    heartbeatS: heartbeat / 1000,
    ttlMs,
    probeIntervalMs: duration('probe-interval', values['probe-interval']),
    maxPerIp: count('max-per-ip', values['max-per-ip']),
    maxListings: count('max-listings', values['max-listings']),
  };
}
