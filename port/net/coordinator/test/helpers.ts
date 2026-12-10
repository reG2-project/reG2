// What the game sends or reads: the coordinator itself never needs these.
import { readFileSync } from 'node:fs';
import { Registry, type RegistryConfig } from '../src/registry.ts';
import { UdpServer } from '../src/udp.ts';
import {
  ACK_LISTED,
  ACK_REACHABLE,
  ACK_SIZE,
  COOKIE_SIZE,
  MAGIC,
  MSG_ACK,
  MSG_COOKIE,
  MSG_HEARTBEAT,
  packetType,
  WIRE_VERSION,
  type Ack,
  type Heartbeat,
} from '../src/wire.ts';

export function heartbeat(h: Partial<Heartbeat> = {}): Heartbeat {
  return { nonce: 1, publicPort: 0, players: 0, max: 6, flags: 0, name: 'g', map: 'm', build: 'b', cookie: Buffer.alloc(8), ...h };
}

export function encodeHeartbeat(h: Heartbeat, version = WIRE_VERSION): Buffer {
  const head = Buffer.alloc(15);
  MAGIC.copy(head);
  head[4] = MSG_HEARTBEAT;
  head[5] = version;
  head.writeUInt32LE(h.nonce, 6);
  head.writeUInt16LE(h.publicPort, 10);
  head[12] = h.players;
  head[13] = h.max;
  head[14] = h.flags;
  const strs = [h.name, h.map, h.build].map((s) => Buffer.concat([Buffer.from([s.length]), Buffer.from(s, 'latin1')]));
  return Buffer.concat([head, ...strs, h.cookie]);
}

export function parseAck(b: Buffer): Ack | undefined {
  if (packetType(b) !== MSG_ACK || b.length < ACK_SIZE) return undefined;
  return {
    nonce: b.readUInt32LE(5),
    reachable: (b[9] & ACK_REACHABLE) !== 0,
    listed: (b[9] & ACK_LISTED) !== 0,
    interval: b[10],
    token: Buffer.from(b.subarray(11, 19)),
    ip: [...b.subarray(19, 23)].join('.'),
    port: b.readUInt16LE(23),
  };
}

export function parseCookie(b: Buffer): { nonce: number; cookie: Buffer } | undefined {
  if (packetType(b) !== MSG_COOKIE || b.length < COOKIE_SIZE) return undefined;
  return { nonce: b.readUInt32LE(5), cookie: Buffer.from(b.subarray(9, 17)) };
}

export function readGolden(): Record<string, Buffer> {
  const out: Record<string, Buffer> = {};
  for (const line of readFileSync(new URL('../../testdata/coordinator_wire.txt', import.meta.url), 'utf8').split('\n')) {
    const f = line.trim().split(/\s+/);
    if (f.length === 2 && !line.startsWith('#')) out[f[0]] = Buffer.from(f[1], 'hex');
  }
  return out;
}

export const testCfg: RegistryConfig = { ttlMs: 35_000, probeIntervalMs: 30_000, maxPerIp: 2, maxListings: 3 };

export interface Sent {
  b: Buffer;
  ip: string;
  port: number;
  probe: boolean;
}

// A UdpServer whose answers are recorded, on a clock the test moves.
export function testUdp(cfg: Partial<RegistryConfig> = {}) {
  const clock = { t: 1_000_000_000 };
  const sent: Sent[] = [];
  const reg = new Registry({ ttlMs: 60_000, probeIntervalMs: 60_000, maxPerIp: 4, maxListings: 500, ...cfg });
  const udp = new UdpServer({
    reg,
    intervalS: 10,
    now: () => clock.t,
    send: (b, ip, port) => sent.push({ b, ip, port, probe: false }),
    sendProbe: (b, ip, port) => sent.push({ b, ip, port, probe: true }),
  });
  return { udp, reg, sent, clock };
}
