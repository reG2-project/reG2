// What the game sends or reads: the coordinator itself never needs these.
import { readFileSync } from 'node:fs';
import { Registry, type RegistryConfig } from '../src/registry.ts';
import { UdpServer } from '../src/udp.ts';
import {
  ACK_LISTED,
  ACK_REACHABLE,
  bodyReader,
  MSG_ACK,
  MSG_COOKIE,
  MSG_HEARTBEAT,
  WIRE_VERSION,
  Writer,
  type Ack,
  type Heartbeat,
} from '../src/wire.ts';

export function heartbeat(fields: Partial<Heartbeat> = {}): Heartbeat {
  return { nonce: 1, publicPort: 0, players: 0, max: 6, flags: 0, name: 'g', map: 'm', build: 'b', cookie: Buffer.alloc(8), ...fields };
}

export function encodeHeartbeat(heartbeat: Heartbeat, version = WIRE_VERSION): Buffer {
  return new Writer(MSG_HEARTBEAT)
    .u8(version)
    .u32(heartbeat.nonce)
    .u16(heartbeat.publicPort)
    .u8(heartbeat.players)
    .u8(heartbeat.max)
    .u8(heartbeat.flags)
    .string(heartbeat.name)
    .string(heartbeat.map)
    .string(heartbeat.build)
    .bytes(heartbeat.cookie)
    .done();
}

// parseAck and parseCookie throw on a short packet: in a test that is a failure.
export function parseAck(packet: Buffer): Ack | undefined {
  const reader = bodyReader(packet, MSG_ACK);
  if (!reader) return undefined;
  const nonce = reader.u32();
  const flags = reader.u8();
  return {
    nonce,
    reachable: (flags & ACK_REACHABLE) !== 0,
    listed: (flags & ACK_LISTED) !== 0,
    interval: reader.u8(),
    token: reader.bytes(8),
    ip: [...reader.bytes(4)].join('.'),
    port: reader.u16(),
  };
}

export function parseCookie(packet: Buffer): { nonce: number; cookie: Buffer } | undefined {
  const reader = bodyReader(packet, MSG_COOKIE);
  return reader && { nonce: reader.u32(), cookie: reader.bytes(8) };
}

export function readGolden(): Record<string, Buffer> {
  const out: Record<string, Buffer> = {};
  for (const line of readFileSync(new URL('../../testdata/coordinator_wire.txt', import.meta.url), 'utf8').split('\n')) {
    const fields = line.trim().split(/\s+/);
    if (fields.length === 2 && !line.startsWith('#')) out[fields[0]] = Buffer.from(fields[1], 'hex');
  }
  return out;
}

export const testCfg: RegistryConfig = { ttlMs: 35_000, probeIntervalMs: 30_000, maxPerIp: 2, maxListings: 3 };

export interface Sent {
  packet: Buffer;
  ip: string;
  port: number;
  probe: boolean;
}

// A UdpServer whose answers are recorded, on a clock the test moves.
export function testUdp(config: Partial<RegistryConfig> = {}) {
  const clock = { time: 1_000_000_000 };
  const sent: Sent[] = [];
  const registry = new Registry({ ttlMs: 60_000, probeIntervalMs: 60_000, maxPerIp: 4, maxListings: 500, ...config });
  const udp = new UdpServer({
    reg: registry,
    intervalS: 10,
    now: () => clock.time,
    send: (packet, ip, port) => sent.push({ packet, ip, port, probe: false }),
    sendProbe: (packet, ip, port) => sent.push({ packet, ip, port, probe: true }),
  });
  return { udp, registry, sent, clock };
}
