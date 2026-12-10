import ipaddr from 'ipaddr.js';
import { LRUCache } from 'lru-cache';

// What the per-IP limits count: an IPv4 address, or an IPv6 /64, which one host often gets whole.
export function ipKey(ip: string): string {
  if (!ipaddr.isValid(ip)) return ip;
  // process() turns an IPv4-mapped IPv6 address (::ffff:1.2.3.4) back into IPv4.
  const address = ipaddr.process(ip);
  if (address.kind() === 'ipv4') return address.toString();
  const prefix64 = (address as ipaddr.IPv6).parts.slice(0, 4);
  return new ipaddr.IPv6([...prefix64, 0, 0, 0, 0]).toString();
}

// A fixed window of `points` packets per IP. The LRU caps the IPs tracked, so a flood of spoofed sources can't grow
// it: past the cap the least recently seen IP goes, which at worst gives that IP a fresh window.
export class IpRateLimit {
  // Packets seen per IP key. An entry expires windowMs after its first packet, which starts a new window.
  readonly #hits: LRUCache<string, { count: number }>;
  readonly #points: number;

  constructor(points: number, windowMs: number, maxIps = 65536, now: () => number = performance.now.bind(performance)) {
    this.#points = points;
    this.#hits = new LRUCache({ max: maxIps, ttl: windowMs, ttlResolution: 0, perf: { now } });
  }

  // Counts one packet from ip and tells whether it is within the limit.
  allow(ip: string): boolean {
    const key = ipKey(ip);
    const hit = this.#hits.get(key);
    if (!hit) {
      this.#hits.set(key, { count: 1 });
      return this.#points >= 1;
    }
    return ++hit.count <= this.#points;
  }

  // The number of IPs tracked, for the tests.
  get size(): number {
    return this.#hits.size;
  }
}
