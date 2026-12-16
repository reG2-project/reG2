import { createHmac, randomBytes, timingSafeEqual } from 'node:crypto';

export const COOKIE_SLICE_MS = 60_000;

// Proves a heartbeat's source receives what is sent to it without keeping state for unproven sources (as SYN
// cookies): an HMAC of the address and the minute, valid that minute and the next.
export class CookieJar {
  // New at each start: servers get a fresh cookie after a restart.
  readonly #key = randomBytes(32);

  // The cookie of ip:port for one time slice (a minute number).
  #at(ip: string, port: number, slice: number): Buffer {
    return createHmac('sha256', this.#key).update(`${ip} ${port} ${slice}`).digest().subarray(0, 8);
  }

  // The cookie of ip:port for the current minute.
  cookie(ip: string, port: number, now: number): Buffer {
    return this.#at(ip, port, Math.floor(now / COOKIE_SLICE_MS));
  }

  // True when cookie is this minute's, so the server needs no new one yet.
  current(ip: string, port: number, cookie: Buffer, now: number): boolean {
    return timingSafeEqual(cookie, this.cookie(ip, port, now));
  }

  // True when cookie is this minute's or the previous one's.
  valid(ip: string, port: number, cookie: Buffer, now: number): boolean {
    return this.current(ip, port, cookie, now) || timingSafeEqual(cookie, this.cookie(ip, port, now - COOKIE_SLICE_MS));
  }
}
