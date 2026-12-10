import { parseArgs } from 'node:util';
import ms from 'ms';

export interface Config {
  udp: HostPort;
  probe: HostPort;
  http: HostPort;
  trustProxy: string[];
  heartbeatS: number;
  ttlMs: number;
  probeIntervalMs: number;
  maxPerIp: number;
  maxListings: number;
  deny?: string;
}

export interface HostPort {
  host: string; // '' for every address
  port: number;
}

export const USAGE = `reg2-coordinator [options]   (-name and --name both work)
  --udp ADDR             heartbeats                          (:27900)
  --probe ADDR           probes are sent from here, another port or better another IP of the host   (:0)
  --http ADDR            GET /servers                        (:27900)
  --trusted-proxy LIST   comma separated addresses or prefixes whose X-Forwarded-For is believed   (127.0.0.1,::1)
  --heartbeat DUR        heartbeat interval asked of servers, whole seconds from 1s to 120s   (10s)
  --ttl DUR              a listing without a heartbeat for this long goes   (35s)
  --probe-interval DUR   time between probes of a listing    (30s)
  --max-per-ip N         listings per IP                     (4)
  --max-listings N       listings in all                     (500)
  --deny FILE            IPv4 prefixes and name words refused, one per line, read again on SIGHUP`;

const options = {
  udp: { type: 'string', default: ':27900' },
  probe: { type: 'string', default: ':0' },
  http: { type: 'string', default: ':27900' },
  'trusted-proxy': { type: 'string', default: '127.0.0.1,::1' },
  heartbeat: { type: 'string', default: '10s' },
  ttl: { type: 'string', default: '35s' },
  'probe-interval': { type: 'string', default: '30s' },
  'max-per-ip': { type: 'string', default: '4' },
  'max-listings': { type: 'string', default: '500' },
  deny: { type: 'string' },
  help: { type: 'boolean', short: 'h' },
} as const;

export function parseHostPort(s: string): HostPort {
  const m = /^(?:\[([^\]]+)\]|([^:]*)):(\d+)$/.exec(s);
  const port = Number(m?.[3]);
  if (!m || port > 65535) throw new Error(`${s}: not host:port`);
  return { host: m[1] ?? m[2], port };
}

function duration(name: string, s: string): number {
  const v = ms(s as ms.StringValue);
  if (!Number.isFinite(v) || v <= 0) throw new Error(`--${name} ${s}: not a duration such as 10s`);
  return v;
}

function count(name: string, s: string): number {
  if (!/^\d+$/.test(s) || Number(s) < 1) throw new Error(`--${name} ${s}: not a positive number`);
  return Number(s);
}

// Throws on a bad option; undefined for --help.
export function parseConfig(argv: string[]): Config | undefined {
  // The Go coordinator's single dash flags (-udp :27900) still work.
  const args = argv.map((a) => (/^-[a-z][a-z-]+(=|$)/.test(a) ? `-${a}` : a));
  const { values: v } = parseArgs({ args, options, strict: true, allowPositionals: false });
  if (v.help) return undefined;
  const heartbeat = duration('heartbeat', v.heartbeat);
  // The ack gives the interval in whole seconds in one byte, and servers take 1 to 120.
  if (heartbeat % 1000 !== 0 || heartbeat > 120_000) throw new Error(`--heartbeat ${v.heartbeat}: whole seconds from 1s to 120s`);
  const ttlMs = duration('ttl', v.ttl);
  if (ttlMs <= heartbeat) throw new Error(`--ttl ${v.ttl}: longer than the heartbeat interval`);
  return {
    udp: parseHostPort(v.udp),
    probe: parseHostPort(v.probe),
    http: parseHostPort(v.http),
    trustProxy: v['trusted-proxy'].split(',').map((s) => s.trim()).filter(Boolean),
    heartbeatS: heartbeat / 1000,
    ttlMs,
    probeIntervalMs: duration('probe-interval', v['probe-interval']),
    maxPerIp: count('max-per-ip', v['max-per-ip']),
    maxListings: count('max-listings', v['max-listings']),
    deny: v.deny,
  };
}
