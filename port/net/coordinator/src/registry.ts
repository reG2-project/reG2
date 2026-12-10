import { randomBytes } from 'node:crypto';
import type { Logger } from 'pino';
import type { DenyList } from './deny.ts';
import { FLAG_PASSWORD, FLAG_PRIVATE, MODE_SHIFT, MODES, type Ack, type Heartbeat } from './wire.ts';

export interface RegistryConfig {
  ttlMs: number; // a listing without a heartbeat for this long goes
  probeIntervalMs: number;
  maxPerIp: number;
  maxListings: number;
}

export interface Probe {
  ip: string;
  port: number;
  token: Buffer;
}

// A listing as GET /servers shows it.
export interface Entry {
  name: string;
  map: string;
  players: number;
  max: number;
  version: string;
  mode: string;
  password: boolean;
  address: string;
}

interface Listing {
  ip: string; // the heartbeat's source
  port: number;
  publicPort: number; // where players join: the heartbeat's public port, else its source port
  token: Buffer;
  hb: Heartbeat;
  lastSeen: number;
  probeSent: number;
  probeToken: string;
  lastReply: number; // 0 before any
}

// Every server that heartbeats, public or private, by its heartbeat's source address. All times are ms.
export class Registry {
  readonly cfg: RegistryConfig;
  readonly #log: Logger | undefined;
  readonly #byAddr = new Map<string, Listing>();
  readonly #byProbe = new Map<string, Listing>();
  readonly #perIp = new Map<string, number>();
  #deny: DenyList | undefined;

  constructor(cfg: RegistryConfig, log?: Logger) {
    this.cfg = cfg;
    this.#log = log;
  }

  get size(): number {
    return this.#byAddr.size;
  }

  // A listing stays reachable while one of its last two probes was answered.
  #reachable(l: Listing, now: number): boolean {
    return l.lastReply > 0 && now - l.lastReply < 2 * this.cfg.probeIntervalMs + 5000;
  }

  // Registers or refreshes the listing of ip:port, undefined when refused. A new listing, or one whose public port
  // changed, is probed at once.
  heartbeat(ip: string, port: number, hb: Heartbeat, now: number): { ack: Omit<Ack, 'interval'>; probe?: Probe } | undefined {
    const key = `${ip}:${port}`;
    let l = this.#byAddr.get(key);
    if (this.#deny?.denied(ip, hb.name)) {
      if (l) this.#remove(l, 'denied');
      return undefined;
    }
    let probe: Probe | undefined;
    const publicPort = hb.publicPort || port;
    if (!l) {
      if ((this.#perIp.get(ip) ?? 0) >= this.cfg.maxPerIp || this.#byAddr.size >= this.cfg.maxListings) return undefined;
      l = { ip, port, publicPort, token: randomBytes(8), hb, lastSeen: now, probeSent: 0, probeToken: '', lastReply: 0 };
      this.#byAddr.set(key, l);
      this.#perIp.set(ip, (this.#perIp.get(ip) ?? 0) + 1);
      probe = this.#startProbe(l, now);
      this.#log?.info({ ip, port, name: hb.name, private: (hb.flags & FLAG_PRIVATE) !== 0 }, 'listing added');
    } else if (publicPort !== l.publicPort) {
      l.publicPort = publicPort;
      l.lastReply = 0;
      probe = this.#startProbe(l, now);
    }
    l.hb = hb;
    l.lastSeen = now;
    const reachable = this.#reachable(l, now);
    const ack = { nonce: hb.nonce, reachable, listed: reachable && (hb.flags & FLAG_PRIVATE) === 0, token: l.token, ip, port: publicPort };
    return { ack, probe };
  }

  #startProbe(l: Listing, now: number): Probe {
    this.#byProbe.delete(l.probeToken);
    const token = randomBytes(8);
    l.probeToken = token.toString('hex');
    l.probeSent = now;
    this.#byProbe.set(l.probeToken, l);
    return { ip: l.ip, port: l.publicPort, token };
  }

  // Marks reachable the listing whose probe carried token when the reply comes from its IP. The port may differ: a NAT
  // that changes ports answers from another one.
  probeReply(ip: string, token: Buffer, now: number): boolean {
    const l = this.#byProbe.get(token.toString('hex'));
    if (!l || l.ip !== ip) return false;
    l.lastReply = now;
    return true;
  }

  // Drops the listing of ip:port at once when token is the one its acks carry.
  goodbye(ip: string, port: number, token: Buffer): boolean {
    const l = this.#byAddr.get(`${ip}:${port}`);
    if (!l || !l.token.equals(token)) return false;
    this.#remove(l, 'goodbye');
    return true;
  }

  #remove(l: Listing, why: string): void {
    this.#log?.info({ ip: l.ip, port: l.port, name: l.hb.name }, `listing dropped (${why})`);
    this.#byAddr.delete(`${l.ip}:${l.port}`);
    this.#byProbe.delete(l.probeToken);
    const n = (this.#perIp.get(l.ip) ?? 1) - 1;
    if (n > 0) this.#perIp.set(l.ip, n);
    else this.#perIp.delete(l.ip);
  }

  setDeny(d: DenyList | undefined): void {
    this.#deny = d;
    for (const l of this.#byAddr.values()) if (d?.denied(l.ip, l.hb.name)) this.#remove(l, 'denied');
  }

  // Drops the listings whose heartbeats stopped and returns the probes now due.
  tick(now: number): Probe[] {
    const probes: Probe[] = [];
    for (const l of this.#byAddr.values()) {
      if (now - l.lastSeen >= this.cfg.ttlMs) this.#remove(l, 'no heartbeat');
      else if (now - l.probeSent >= this.cfg.probeIntervalMs) probes.push(this.#startProbe(l, now));
    }
    return probes;
  }

  // The public and reachable listings, the fullest first.
  list(now: number): Entry[] {
    return [...this.#byAddr.values()]
      .filter((l) => (l.hb.flags & FLAG_PRIVATE) === 0 && this.#reachable(l, now))
      .map((l) => ({
        name: l.hb.name,
        map: l.hb.map,
        players: l.hb.players,
        max: l.hb.max,
        version: l.hb.build,
        mode: MODES[(l.hb.flags >> MODE_SHIFT) & 3],
        password: (l.hb.flags & FLAG_PASSWORD) !== 0,
        address: `${l.ip}:${l.publicPort}`,
      }))
      .sort((a, b) => b.players - a.players || a.name.localeCompare(b.name) || a.address.localeCompare(b.address));
  }

  // Internal state, for the tests' invariant checks.
  counts(): { byAddr: number; byProbe: number; perIp: number; perIpTotal: number; maxPerIp: number } {
    const per = [...this.#perIp.values()];
    return {
      byAddr: this.#byAddr.size,
      byProbe: this.#byProbe.size,
      perIp: this.#perIp.size,
      perIpTotal: per.reduce((a, b) => a + b, 0),
      maxPerIp: Math.max(0, ...per),
    };
  }
}
