import assert from 'node:assert/strict';
import { test } from 'node:test';
import fc from 'fast-check';
import { MAX_BUILD, MAX_MAP, MAX_NAME, MAX_PLAYERS, MSG_ACK, MSG_COOKIE, MSG_GOODBYE, MSG_HEARTBEAT, packetType, parseHeartbeat } from '../src/wire.ts';
import { encodeHeartbeat, heartbeat, parseAck, readGolden, testUdp } from './helpers.ts';

const runs = Number(process.env.FUZZ_RUNS ?? 2000);
const golden = Object.values(readGolden());

const asciiString = (max: number) => fc.string({ maxLength: max + 2, unit: 'binary-ascii' });
const validHeartbeat = fc
  .record({
    nonce: fc.nat(), publicPort: fc.integer({ min: 0, max: 65535 }), players: fc.nat(255), max: fc.nat(255), flags: fc.nat(255),
    name: asciiString(MAX_NAME), map: asciiString(MAX_MAP), build: asciiString(MAX_BUILD),
  })
  .map((fields) => encodeHeartbeat(heartbeat(fields)));

// A heartbeat from random fields, random bytes, or a golden vector with bytes flipped, cut or added.
const packet = fc.oneof(
  { arbitrary: validHeartbeat, weight: 3 },
  fc.uint8Array({ maxLength: 120 }).map((bytes) => Buffer.from(bytes)),
  fc
    .tuple(fc.constantFrom(...golden), fc.array(fc.tuple(fc.nat(), fc.integer({ min: 0, max: 255 })), { maxLength: 6 }), fc.integer({ min: -20, max: 20 }))
    .map(([vector, flips, resize]) => {
      const mutated = Buffer.concat([vector, Buffer.alloc(Math.max(0, resize))]).subarray(0, Math.max(0, vector.length + Math.min(0, resize)));
      for (const [at, value] of flips) if (mutated.length) mutated[at % mutated.length] = value;
      return Buffer.from(mutated);
    }),
);

const printable = (text: string) => /^[\x20-\x7e]*$/.test(text);

test('fuzz: parseHeartbeat never throws and keeps its invariants', () => {
  fc.assert(
    fc.property(packet, (bytes) => {
      const parsed = parseHeartbeat(bytes);
      if (!parsed) return;
      assert.ok(parsed.name && parsed.name === parsed.name.trim() && parsed.name.length <= MAX_NAME);
      assert.ok(parsed.map.length <= MAX_MAP && parsed.build.length <= MAX_BUILD && printable(parsed.name + parsed.map + parsed.build));
      assert.ok(parsed.max <= MAX_PLAYERS && parsed.players <= parsed.max && parsed.cookie.length === 8);
    }),
    { numRuns: runs * 5 },
  );
});

// A sequence of packets from three sources; a step may put in a valid cookie or the first listing's token, and move the
// clock. No packet throws, an unproven one only ever gets a cookie no larger than itself, and the registry stays
// consistent and within its caps.
test('fuzz: UDP handling never throws or amplifies to unproven sources', () => {
  let acks = 0;
  const sources = [['203.0.113.5', 27920], ['203.0.113.5', 27921], ['198.51.100.7', 4000]] as const;
  const randomStep = fc.record({ source: fc.nat(2), validCookie: fc.boolean(), knownToken: fc.boolean(), later: fc.nat(40_000), packet });
  fc.assert(
    fc.property(fc.array(randomStep, { maxLength: 30 }), (steps) => {
      const { udp, registry, sent, clock } = testUdp({ maxPerIp: 2, maxListings: 3, ttlMs: 35_000, probeIntervalMs: 10_000 });
      const tokens: Buffer[] = [];
      for (const step of steps) {
        const [ip, port] = sources[step.source];
        let input: Buffer = Buffer.from(step.packet);
        const parsed = parseHeartbeat(input);
        if (parsed && step.validCookie) input = encodeHeartbeat({ ...parsed, cookie: udp.cookies.cookie(ip, port, clock.time) });
        if (packetType(input) === MSG_GOODBYE && input.length >= 13 && step.knownToken && tokens.length) tokens[0].copy(input, 5);
        const heartbeatIn = parseHeartbeat(input);
        const proven = packetType(input) === MSG_HEARTBEAT && !!heartbeatIn && udp.cookies.valid(ip, port, heartbeatIn.cookie, clock.time);
        sent.length = 0;
        udp.handle(input, ip, port);
        for (const out of sent) {
          if (packetType(out.packet) === MSG_ACK) {
            acks++;
            tokens.push(parseAck(out.packet)!.token);
          }
          if (!proven) assert.ok(packetType(out.packet) === MSG_COOKIE && out.packet.length <= input.length && out.ip === ip && out.port === port);
        }
        clock.time += step.later;
        udp.tick();
        const counts = registry.counts();
        assert.ok(counts.byAddress <= 3 && counts.maxPerIp <= 2 && counts.byProbe === counts.byAddress);
      }
    }),
    { numRuns: runs / 4 },
  );
  assert.ok(acks > runs / 10, `only ${acks} acks: the fuzz rarely reaches a listing`);
});
