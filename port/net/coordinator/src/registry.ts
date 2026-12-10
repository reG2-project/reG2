import { randomBytes } from 'node:crypto';
import type { Logger } from 'pino';
import { FLAG_PASSWORD, FLAG_PRIVATE, MODE_SHIFT, MODES, type Ack, type Heartbeat } from './wire.ts';

export interface RegistryConfig {
  ttlMs: number; // a listing without a heartbeat for this long goes
  probeIntervalMs: number;
  maxPerIp: number;
  maxListings: number;
}

// A probe to send: a random token to ip:port, which the server must send back.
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
  token: Buffer; // the host token, which the server's goodbye must carry
  heartbeat: Heartbeat; // the last one
  lastSeen: number;
  probeSent: number;
  probeToken: string; // hex, the key in #byProbe
  lastReply: number; // 0 before any
}

// Every server that heartbeats, public or private, by its heartbeat's source address. All times are ms.
export class Registry {
  readonly cfg: RegistryConfig;
  readonly #log: Logger | undefined;
  readonly #byAddress = new Map<string, Listing>(); // key "ip:port"
  readonly #byProbe = new Map<string, Listing>(); // key: the pending probe's token in hex

  constructor(cfg: RegistryConfig, log?: Logger) {
    this.cfg = cfg;
    this.#log = log;
  }

  // The number of listings, private ones included.
  get size(): number {
    return this.#byAddress.size;
  }

  // A listing stays reachable while one of its last two probes was answered, with 5 s for the reply to arrive.
  #reachable(listing: Listing, now: number): boolean {
    return listing.lastReply > 0 && now - listing.lastReply < 2 * this.cfg.probeIntervalMs + 5000;
  }

  // Registers or refreshes the listing of ip:port, undefined when refused. A new listing, or one whose public port
  // changed, is probed at once.
  heartbeat(ip: string, port: number, heartbeat: Heartbeat, now: number): { ack: Omit<Ack, 'interval'>; probe?: Probe } | undefined {
    const key = `${ip}:${port}`;
    let listing = this.#byAddress.get(key);
    let probe: Probe | undefined;
    const publicPort = heartbeat.publicPort || port;
    if (!listing) {
      if (this.#countForIp(ip) >= this.cfg.maxPerIp) return undefined;
      if (this.#byAddress.size >= this.cfg.maxListings && !this.#evictUnlisted(now)) return undefined;
      listing = { ip, port, publicPort, token: randomBytes(8), heartbeat, lastSeen: now, probeSent: 0, probeToken: '', lastReply: 0 };
      this.#byAddress.set(key, listing);
      probe = this.#startProbe(listing, now);
      this.#log?.info({ ip, port, name: heartbeat.name, private: (heartbeat.flags & FLAG_PRIVATE) !== 0 }, 'listing added');
    } else if (publicPort !== listing.publicPort) {
      // Another port to check: reachable again only once a probe to it is answered.
      listing.publicPort = publicPort;
      listing.lastReply = 0;
      probe = this.#startProbe(listing, now);
    }
    listing.heartbeat = heartbeat;
    listing.lastSeen = now;
    const reachable = this.#reachable(listing, now);
    const listed = reachable && (heartbeat.flags & FLAG_PRIVATE) === 0;
    const ack = { nonce: heartbeat.nonce, reachable, listed, token: listing.token, ip, port: publicPort };
    return { ack, probe };
  }

  // Gives the listing a new probe token, forgetting the previous one, and returns the probe to send.
  #startProbe(listing: Listing, now: number): Probe {
    this.#byProbe.delete(listing.probeToken);
    const token = randomBytes(8);
    listing.probeToken = token.toString('hex');
    listing.probeSent = now;
    this.#byProbe.set(listing.probeToken, listing);
    return { ip: listing.ip, port: listing.publicPort, token };
  }

  // Marks reachable the listing whose probe carried token when the reply comes from its IP. The port may differ: a NAT
  // that changes ports answers from another one.
  probeReply(ip: string, token: Buffer, now: number): boolean {
    const listing = this.#byProbe.get(token.toString('hex'));
    if (!listing || listing.ip !== ip) return false;
    listing.lastReply = now;
    return true;
  }

  // Drops the listing of ip:port at once when token is the one its acks carry.
  goodbye(ip: string, port: number, token: Buffer): boolean {
    const listing = this.#byAddress.get(`${ip}:${port}`);
    if (!listing || !listing.token.equals(token)) return false;
    this.#remove(listing, 'goodbye');
    return true;
  }

  // Forgets a listing and its pending probe; reason goes to the log.
  #remove(listing: Listing, reason: string): void {
    this.#log?.info({ ip: listing.ip, port: listing.port, name: listing.heartbeat.name }, `listing dropped (${reason})`);
    this.#byAddress.delete(`${listing.ip}:${listing.port}`);
    this.#byProbe.delete(listing.probeToken);
  }

  // Makes room by dropping the oldest listing that GET /servers doesn't show (private or unreachable), so listings
  // nobody can join can't keep new servers out. False when every listing is shown.
  #evictUnlisted(now: number): boolean {
    for (const listing of this.#byAddress.values()) {
      if ((listing.heartbeat.flags & FLAG_PRIVATE) !== 0 || !this.#reachable(listing, now)) {
        this.#remove(listing, 'registry full');
        return true;
      }
    }
    return false;
  }

  // A scan is cheap: there are 500 listings at most.
  #countForIp(ip: string): number {
    let count = 0;
    for (const listing of this.#byAddress.values()) if (listing.ip === ip) count++;
    return count;
  }

  // Drops the listings whose heartbeats stopped and returns the probes now due.
  tick(now: number): Probe[] {
    const probes: Probe[] = [];
    for (const listing of this.#byAddress.values()) {
      if (now - listing.lastSeen >= this.cfg.ttlMs) this.#remove(listing, 'no heartbeat');
      else if (now - listing.probeSent >= this.cfg.probeIntervalMs) probes.push(this.#startProbe(listing, now));
    }
    return probes;
  }

  // The public and reachable listings, the fullest first, then by name and address so the order is stable.
  list(now: number): Entry[] {
    return [...this.#byAddress.values()]
      .filter((listing) => (listing.heartbeat.flags & FLAG_PRIVATE) === 0 && this.#reachable(listing, now))
      .map(({ heartbeat, ip, publicPort }) => ({
        name: heartbeat.name,
        map: heartbeat.map,
        players: heartbeat.players,
        max: heartbeat.max,
        version: heartbeat.build,
        mode: MODES[(heartbeat.flags >> MODE_SHIFT) & 3],
        password: (heartbeat.flags & FLAG_PASSWORD) !== 0,
        address: `${ip}:${publicPort}`,
      }))
      .sort(
        (first, second) =>
          second.players - first.players || first.name.localeCompare(second.name) || first.address.localeCompare(second.address),
      );
  }

  // Internal state, for the tests' invariant checks.
  counts(): { byAddress: number; byProbe: number; maxPerIp: number } {
    const ips = [...this.#byAddress.values()].map((listing) => listing.ip);
    return {
      byAddress: this.#byAddress.size,
      byProbe: this.#byProbe.size,
      maxPerIp: Math.max(0, ...ips.map((ip) => this.#countForIp(ip))),
    };
  }
}
