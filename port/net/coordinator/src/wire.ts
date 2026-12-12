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

// Heartbeat flags: password, private, and the game mode in bits 2-3 (an index into MODES).
export const FLAG_PASSWORD = 1 << 0;
export const FLAG_PRIVATE = 1 << 1;
export const MODE_SHIFT = 2;
export const MODES = ['', 'frags', 'points', 'tag'] as const;
// Ack flags.
export const ACK_REACHABLE = 1 << 0;
export const ACK_LISTED = 1 << 1;

export const MAX_NAME = 32;
export const MAX_MAP = 20;
export const MAX_BUILD = 40;
export const MAX_PLAYERS = 10;

// Packet sizes, which the anti amplification rule compares (README.md, Security).
export const ACK_SIZE = 25;
export const PROBE_SIZE = 13;
export const COOKIE_SIZE = 17;
export const GOODBYE_SIZE = 13;
// The shortest heartbeat parseHeartbeat takes: a one-letter name, empty map and build.
export const MIN_HEARTBEAT = 27;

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

// Reads a packet's fields in order. Throws a RangeError past the end or on a string longer than allowed.
export class Reader {
  #offset = 0;
  readonly #packet: Buffer;

  constructor(packet: Buffer) {
    this.#packet = packet;
  }

  u8(): number {
    return this.#packet.readUInt8(this.#offset++);
  }

  u16(): number {
    const value = this.#packet.readUInt16LE(this.#offset);
    this.#offset += 2;
    return value;
  }

  u32(): number {
    const value = this.#packet.readUInt32LE(this.#offset);
    this.#offset += 4;
    return value;
  }

  bytes(length: number): Buffer {
    if (this.#offset + length > this.#packet.length) throw new RangeError('packet too short');
    const start = this.#offset;
    this.#offset += length;
    return Buffer.from(this.#packet.subarray(start, this.#offset));
  }

  // Control and non-ASCII bytes become '?', so names are safe to show and to log.
  string(maxLength: number): string {
    const length = this.u8();
    if (length > maxLength) throw new RangeError('string too long');
    return String.fromCharCode(...this.bytes(length).map((byte) => (byte < 0x20 || byte > 0x7e ? 0x3f : byte)));
  }
}

// Builds a packet field by field; the header (MAGIC and the type) comes first.
export class Writer {
  readonly #parts: Buffer[];

  constructor(type: number) {
    this.#parts = [MAGIC, Buffer.from([type])];
  }

  u8(value: number): this {
    this.#parts.push(Buffer.from([value]));
    return this;
  }

  u16(value: number): this {
    const part = Buffer.alloc(2);
    part.writeUInt16LE(value);
    this.#parts.push(part);
    return this;
  }

  u32(value: number): this {
    const part = Buffer.alloc(4);
    part.writeUInt32LE(value);
    this.#parts.push(part);
    return this;
  }

  bytes(value: Buffer): this {
    this.#parts.push(value);
    return this;
  }

  string(value: string): this {
    return this.u8(value.length).bytes(Buffer.from(value, 'latin1'));
  }

  // The packet, all fields joined.
  done(): Buffer {
    return Buffer.concat(this.#parts);
  }
}

// The message type of a reG2 packet, 0 for anything else.
export function packetType(packet: Buffer): number {
  return packet.length > MAGIC.length && packet.subarray(0, MAGIC.length).equals(MAGIC) ? packet[MAGIC.length] : 0;
}

// A reader past the header of a packet of that type, undefined for another type.
export function bodyReader(packet: Buffer, type: number): Reader | undefined {
  if (packetType(packet) !== type) return undefined;
  const reader = new Reader(packet);
  reader.bytes(MAGIC.length + 1);
  return reader;
}

// Decodes a heartbeat, undefined when it is malformed, too old or has a blank name.
export function parseHeartbeat(packet: Buffer): Heartbeat | undefined {
  const reader = bodyReader(packet, MSG_HEARTBEAT);
  if (!reader) return undefined;
  try {
    if (reader.u8() < WIRE_VERSION) return undefined;
    const nonce = reader.u32();
    const publicPort = reader.u16();
    const players = reader.u8();
    const max = Math.min(reader.u8(), MAX_PLAYERS);
    const flags = reader.u8();
    const name = reader.string(MAX_NAME).trim();
    const map = reader.string(MAX_MAP).trim();
    const build = reader.string(MAX_BUILD);
    const cookie = reader.bytes(8);
    if (!name) return undefined;
    return { nonce, publicPort, players: Math.min(players, max), max, flags, name, map, build, cookie };
  } catch (error) {
    if (error instanceof RangeError) return undefined;
    throw error;
  }
}

// The answer to a proven heartbeat: whether the server is reachable and listed, when to send the next heartbeat, the
// token its goodbye must carry, and its public address as seen from here.
export function encodeAck(ack: Ack): Buffer {
  return new Writer(MSG_ACK)
    .u32(ack.nonce)
    .u8((ack.reachable ? ACK_REACHABLE : 0) | (ack.listed ? ACK_LISTED : 0))
    .u8(ack.interval)
    .bytes(ack.token)
    .bytes(Buffer.from(ack.ip.split('.').map(Number)))
    .u16(ack.port)
    .done();
}

// A message whose whole body is a token: probe, probe reply, goodbye.
export function encodeToken(type: number, token: Buffer): Buffer {
  return new Writer(type).bytes(token).done();
}

// The token of a probe reply or a goodbye.
export function parseToken(packet: Buffer, type: number): Buffer | undefined {
  const reader = bodyReader(packet, type);
  try {
    return reader?.bytes(8);
  } catch {
    return undefined;
  }
}

// The only answer to an unproven heartbeat: the cookie its next heartbeat must carry, with its nonce.
export function encodeCookie(nonce: number, cookie: Buffer): Buffer {
  return new Writer(MSG_COOKIE).u32(nonce).bytes(cookie).done();
}
