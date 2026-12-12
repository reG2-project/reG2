import { Command, InvalidArgumentError, Option } from 'commander';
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

// "host:port", "[ipv6]:port" or ":port" (every address), checked by the URL parser.
export function parseHostPort(text: string): HostPort {
  let url: URL;
  try {
    url = new URL(`udp://${text.startsWith(':') ? `0.0.0.0${text}` : text}`);
  } catch {
    throw new InvalidArgumentError('not host:port');
  }
  if (!url.port || url.pathname || url.search || url.username) throw new InvalidArgumentError('not host:port');
  return { host: text.startsWith(':') ? '' : url.hostname.replace(/^\[(.*)\]$/, '$1'), port: Number(url.port) };
}

// "10s", "1m"... in milliseconds.
function duration(text: string): number {
  const milliseconds = ms(text as ms.StringValue);
  if (!Number.isFinite(milliseconds) || milliseconds <= 0) throw new InvalidArgumentError('not a duration such as 10s');
  return milliseconds;
}

// A count of 1 or more.
function positiveInteger(text: string): number {
  const value = Number(text);
  if (!Number.isInteger(value) || value < 1) throw new InvalidArgumentError('not a positive whole number');
  return value;
}

// Prints the help or an error and exits, as command line tools do; silent: throws instead, for the tests.
export function parseConfig(argv: string[], { silent = false } = {}): Config {
  // The default is shown in the help as typed, and parsed like a typed value.
  const option = <T>(flags: string, description: string, parse: (text: string) => T, typed: string) =>
    new Option(flags, description).argParser(parse).default(parse(typed), typed);
  const program = new Command('reg2-coordinator')
    .addOption(option('--udp <address>', 'heartbeats', parseHostPort, ':27900'))
    .addOption(option('--probe <address>', 'probes are sent from here, another port or better another IP of the host', parseHostPort, ':0'))
    .addOption(option('--http <address>', 'GET /servers, for nginx in front', parseHostPort, '127.0.0.1:27900'))
    .addOption(option('--heartbeat <duration>', 'heartbeat interval asked of servers, whole seconds from 1s to 120s', duration, '10s'))
    .addOption(option('--ttl <duration>', 'a listing without a heartbeat for this long goes', duration, '35s'))
    .addOption(option('--probe-interval <duration>', 'time between probes of a listing', duration, '30s'))
    .addOption(option('--max-per-ip <count>', 'listings per IP', positiveInteger, '4'))
    .addOption(option('--max-listings <count>', 'listings in all', positiveInteger, '500'));
  if (silent) program.exitOverride().configureOutput({ writeOut: () => {}, writeErr: () => {} });
  program.parse(argv, { from: 'user' });
  const options = program.opts();
  // The ack gives the interval in whole seconds in one byte, and servers take 1 to 120.
  if (options.heartbeat % 1000 !== 0 || options.heartbeat > 120_000) program.error('--heartbeat: whole seconds from 1s to 120s');
  if (options.ttl <= options.heartbeat) program.error('--ttl: longer than the heartbeat interval');
  return {
    udp: options.udp,
    probe: options.probe,
    http: options.http,
    heartbeatS: options.heartbeat / 1000,
    ttlMs: options.ttl,
    probeIntervalMs: options.probeInterval,
    maxPerIp: options.maxPerIp,
    maxListings: options.maxListings,
  };
}
