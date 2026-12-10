import { LRUCache } from 'lru-cache';

// A fixed window of `points` packets per IP. The LRU caps the IPs tracked, so a flood of spoofed sources can't grow
// it: past the cap the least recently seen IP goes, which at worst gives that IP a fresh window.
export class IpRateLimit {
  // Packets seen per IP. An entry expires windowMs after its first packet, which starts a new window.
  readonly #hits: LRUCache<string, { count: number }>;
  readonly #points: number;

  constructor(points: number, windowMs: number, maxIps = 65536, now: () => number = performance.now.bind(performance)) {
    this.#points = points;
    this.#hits = new LRUCache({ max: maxIps, ttl: windowMs, ttlResolution: 0, perf: { now } });
  }

  // Counts one packet from ip and tells whether it is within the limit.
  allow(ip: string): boolean {
    const hit = this.#hits.get(ip);
    if (!hit) {
      this.#hits.set(ip, { count: 1 });
      return true;
    }
    return ++hit.count <= this.#points;
  }

  // The number of IPs tracked, for the tests.
  get size(): number {
    return this.#hits.size;
  }
}
