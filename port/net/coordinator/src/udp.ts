import { isIPv4 } from 'node:net';
import { CookieJar } from './cookie.ts';
import { IpRateLimit } from './limit.ts';
import type { Probe, Registry } from './registry.ts';
import {
  encodeAck,
  encodeCookie,
  encodeToken,
  MSG_GOODBYE,
  MSG_HEARTBEAT,
  MSG_PROBE,
  MSG_PROBE_REPLY,
  packetType,
  parseHeartbeat,
  parseToken,
} from './wire.ts';

export type Send = (packet: Buffer, ip: string, port: number) => void;

export interface UdpOptions {
  reg: Registry;
  intervalS: number; // the heartbeat interval the acks ask for
  send: Send; // from the heartbeat socket
  sendProbe: Send; // from the probe socket, so the NAT mapping the heartbeats opened doesn't let probes in
  now?: () => number;
}

// To a source not proven by a cookie, every answer is no larger than its request (a cookie, 17 bytes, to a heartbeat
// of 27 at least), so a spoofed flood can't be amplified. Only a proven source changes state.
export class UdpServer {
  readonly reg: Registry;
  readonly cookies = new CookieJar();
  readonly unproven: IpRateLimit; // what has no valid cookie: its source may be spoofed
  readonly proven: IpRateLimit; // heartbeats with a valid cookie, which a spoofed flood can't spend
  readonly #options: UdpOptions;
  readonly #now: () => number;

  constructor(options: UdpOptions) {
    this.#options = options;
    this.reg = options.reg;
    this.#now = options.now ?? Date.now;
    // 20 packets per IP every 2 s.
    this.unproven = new IpRateLimit(20, 2000, 65536, this.#now);
    this.proven = new IpRateLimit(20, 2000, 65536, this.#now);
  }

  // A packet on the heartbeat socket: a heartbeat or a goodbye, anything else is ignored.
  handle(packet: Buffer, ip: string, port: number): void {
    const now = this.#now();
    const type = packetType(packet);
    if (type === MSG_GOODBYE) {
      const token = parseToken(packet, MSG_GOODBYE);
      if (token && this.unproven.allow(ip)) this.reg.goodbye(ip, port, token);
      return;
    }
    if (type !== MSG_HEARTBEAT || !isIPv4(ip)) return;
    const heartbeat = parseHeartbeat(packet);
    if (!heartbeat) return;
    // An unproven source only gets a cookie, which its next heartbeat must carry.
    if (!this.cookies.valid(ip, port, heartbeat.cookie, now)) {
      if (this.unproven.allow(ip)) this.#options.send(encodeCookie(heartbeat.nonce, this.cookies.cookie(ip, port, now)), ip, port);
      return;
    }
    if (!this.proven.allow(ip)) return;
    const result = this.reg.heartbeat(ip, port, heartbeat, now);
    if (!result) return;
    this.#options.send(encodeAck({ ...result.ack, interval: this.#options.intervalS }), ip, port);
    // The next cookie before this one runs out, so a server never needs the unproven budget a flood can spend.
    if (!this.cookies.current(ip, port, heartbeat.cookie, now)) {
      this.#options.send(encodeCookie(heartbeat.nonce, this.cookies.cookie(ip, port, now)), ip, port);
    }
    if (result.probe) this.sendProbe(result.probe);
  }

  // A reply to the probe socket. No rate limit: nothing is sent back, and a reply counts only with its random token.
  handleProbeReply(packet: Buffer, ip: string): void {
    const token = parseToken(packet, MSG_PROBE_REPLY);
    if (token) this.reg.probeReply(ip, token, this.#now());
  }

  sendProbe(probe: Probe): void {
    this.#options.sendProbe(encodeToken(MSG_PROBE, probe.token), probe.ip, probe.port);
  }

  // Expires listings and sends the probes due; called every second.
  tick(): void {
    for (const probe of this.reg.tick(this.#now())) this.sendProbe(probe);
  }
}
