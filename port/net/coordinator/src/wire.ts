// UDP wire format v2: see README.md. Little-endian, strings are a length byte and printable ASCII.

// ENet would read peer id 0xF52 from these bytes, beyond any peer count the game uses, so the game's intercept
// callback can claim every packet that starts with them.
export const MAGIC = Buffer.from([0xff, 0x52, 0x47, 0x32]);

export const MSG_HEARTBEAT = 1;
export const MSG_ACK = 2;
export const MSG_PROBE = 3;
export const MSG_PROBE_REPLY = 4;
export const MSG_COOKIE = 12;
export const MSG_GOODBYE = 13;

// The lowest version taken: a later one only appends fields.
export const WIRE_VERSION = 2;

export const FLAG_PASSWORD = 1 << 0;
export const FLAG_PRIVATE = 1 << 1;
export const MODE_SHIFT = 2;
export const ACK_REACHABLE = 1 << 0;
export const ACK_LISTED = 1 << 1;

export const MAX_NAME = 32;
export const MAX_MAP = 20;
export const MAX_BUILD = 40;
export const MAX_PLAYERS = 10;

export const ACK_SIZE = 5 + 4 + 1 + 1 + 8 + 4 + 2;
export const PROBE_SIZE = 5 + 8;
export const COOKIE_SIZE = 5 + 4 + 8;
export const GOODBYE_SIZE = 5 + 8;
// The shortest heartbeat parseHeartbeat takes: a one-letter name, empty map and build.
export const MIN_HEARTBEAT = 5 + 1 + 4 + 2 + 3 + 2 + 1 + 1 + 8;

export const MODES = ['', 'frags', 'points', 'tag'] as const;

export interface Heartbeat {
  nonce: number;
  publicPort: number; // the port players join at (a router's mapping), 0: the heartbeat's source port
  players: number;
  max: number;
  flags: number;
  name: string;
  map: string;
  build: string;
  cookie: Buffer; // the last cookie message's, zeros before the first
}

export interface Ack {
  nonce: number;
  reachable: boolean;
  listed: boolean;
  interval: number;
  token: Buffer;
  ip: string; // IPv4, the server's public address as the coordinator sees it
  port: number;
}

export function packetType(b: Buffer): number {
  return b.length >= 5 && b.subarray(0, 4).equals(MAGIC) ? b[4] : 0;
}

function printable(b: Buffer): string {
  return String.fromCharCode(...b.map((c) => (c < 0x20 || c > 0x7e ? 0x3f : c)));
}

export function parseHeartbeat(b: Buffer): Heartbeat | undefined {
  if (packetType(b) !== MSG_HEARTBEAT || b.length < MIN_HEARTBEAT || b[5] < WIRE_VERSION) return undefined;
  let at = 15;
  const str = (max: number): string | undefined => {
    const n = b[at];
    if (n === undefined || n > max || at + 1 + n > b.length) return undefined;
    const s = printable(b.subarray(at + 1, at + 1 + n));
    at += 1 + n;
    return s;
  };
  const name = str(MAX_NAME)?.trim();
  const map = str(MAX_MAP)?.trim();
  const build = str(MAX_BUILD);
  if (!name || map === undefined || build === undefined || at + 8 > b.length) return undefined;
  const max = Math.min(b[13], MAX_PLAYERS);
  return {
    nonce: b.readUInt32LE(6),
    publicPort: b.readUInt16LE(10),
    players: Math.min(b[12], max),
    max,
    flags: b[14],
    name,
    map,
    build,
    cookie: Buffer.from(b.subarray(at, at + 8)),
  };
}

export function encodeAck(a: Ack): Buffer {
  const b = Buffer.alloc(ACK_SIZE);
  MAGIC.copy(b);
  b[4] = MSG_ACK;
  b.writeUInt32LE(a.nonce, 5);
  b[9] = (a.reachable ? ACK_REACHABLE : 0) | (a.listed ? ACK_LISTED : 0);
  b[10] = a.interval;
  a.token.copy(b, 11);
  Buffer.from(a.ip.split('.').map(Number)).copy(b, 19);
  b.writeUInt16LE(a.port, 23);
  return b;
}

export function encodeToken(type: number, token: Buffer): Buffer {
  return Buffer.concat([MAGIC, Buffer.from([type]), token]);
}

// The token of a probe reply or a goodbye.
export function parseToken(b: Buffer, type: number): Buffer | undefined {
  return packetType(b) === type && b.length >= 13 ? Buffer.from(b.subarray(5, 13)) : undefined;
}

export function encodeCookie(nonce: number, cookie: Buffer): Buffer {
  const b = Buffer.alloc(COOKIE_SIZE);
  MAGIC.copy(b);
  b[4] = MSG_COOKIE;
  b.writeUInt32LE(nonce, 5);
  cookie.copy(b, 9);
  return b;
}
