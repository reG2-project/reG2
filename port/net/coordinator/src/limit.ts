import ipaddr from 'ipaddr.js';
import { LRUCache } from 'lru-cache';

// What the per-IP limits count: an IPv4 address, or an IPv6 /64, which one host often gets whole.
export function ipKey(ip: string): string {
  if (!ipaddr.isValid(ip)) return ip;
  const a = ipaddr.process(ip);
  if (a.kind() === 'ipv4') return a.toString();
  const parts = (a as ipaddr.IPv6).parts.slice(0, 4);
  return new ipaddr.IPv6([...parts, 0, 0, 0, 0]).toString();
}

// A fixed window of `points` packets per IP. The LRU caps the IPs tracked, so a flood of spoofed sources can't grow
// it: past the cap the least recently seen IP goes, which at worst gives that IP a fresh window.
export class IpRateLimit {
  readonly #hits: LRUCache<string, { n: number }>;
  readonly #points: number;

  constructor(points: number, windowMs: number, maxIps = 65536, now: () => number = performance.now.bind(performance)) {
    this.#points = points;
    this.#hits = new LRUCache({ max: maxIps, ttl: windowMs, ttlResolution: 0, perf: { now } });
  }

  allow(ip: string): boolean {
    const key = ipKey(ip);
    const hit = this.#hits.get(key);
    if (!hit) {
      this.#hits.set(key, { n: 1 });
      return this.#points >= 1;
    }
    return ++hit.n <= this.#points;
  }

  get size(): number {
    return this.#hits.size;
  }
}
