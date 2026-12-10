import { createHmac, randomBytes, timingSafeEqual } from 'node:crypto';

export const COOKIE_SLICE_MS = 60_000;

// Proves a heartbeat's source receives what is sent to it without keeping state for unproven sources (as SYN
// cookies): an HMAC of the address and the minute, valid that minute and the next.
export class CookieJar {
  readonly #key = randomBytes(32);

  at(ip: string, port: number, slice: number): Buffer {
    return createHmac('sha256', this.#key).update(`${ip} ${port} ${slice}`).digest().subarray(0, 8);
  }

  cookie(ip: string, port: number, now: number): Buffer {
    return this.at(ip, port, Math.floor(now / COOKIE_SLICE_MS));
  }

  current(ip: string, port: number, c: Buffer, now: number): boolean {
    return timingSafeEqual(c, this.cookie(ip, port, now));
  }

  valid(ip: string, port: number, c: Buffer, now: number): boolean {
    return this.current(ip, port, c, now) || timingSafeEqual(c, this.cookie(ip, port, now - COOKIE_SLICE_MS));
  }
}
