import assert from 'node:assert/strict';
import { test } from 'node:test';
import fc from 'fast-check';
import { buildHttp } from '../src/http.ts';
import { Registry } from '../src/registry.ts';
import { MAX_BUILD, MAX_MAP, MAX_NAME, MAX_PLAYERS, MSG_COOKIE, MSG_GOODBYE, MSG_HEARTBEAT, packetType, parseHeartbeat } from '../src/wire.ts';
import { encodeHeartbeat, heartbeat, readGolden, testCfg, testUdp } from './helpers.ts';

const runs = Number(process.env.FUZZ_RUNS ?? 2000);
const golden = Object.values(readGolden());

const str = (max: number) => fc.string({ maxLength: max + 2, unit: 'binary-ascii' });
const validHeartbeat = fc
  .record({
    nonce: fc.nat(), publicPort: fc.integer({ min: 0, max: 65535 }), players: fc.nat(255), max: fc.nat(255), flags: fc.nat(255),
    name: str(MAX_NAME), map: str(MAX_MAP), build: str(MAX_BUILD),
  })
  .map((h) => encodeHeartbeat(heartbeat(h)));

// A heartbeat from random fields, random bytes, or a golden vector with bytes flipped, cut or added.
const packet = fc.oneof(
  { arbitrary: validHeartbeat, weight: 3 },
  fc.uint8Array({ maxLength: 120 }).map((a) => Buffer.from(a)),
  fc
    .tuple(fc.constantFrom(...golden), fc.array(fc.tuple(fc.nat(), fc.integer({ min: 0, max: 255 })), { maxLength: 6 }), fc.integer({ min: -20, max: 20 }))
    .map(([g, flips, resize]) => {
      const b = Buffer.concat([g, Buffer.alloc(Math.max(0, resize))]).subarray(0, Math.max(0, g.length + Math.min(0, resize)));
      for (const [at, v] of flips) if (b.length) b[at % b.length] = v;
      return Buffer.from(b);
    }),
);

const printable = (s: string) => /^[\x20-\x7e]*$/.test(s);

test('fuzz: parseHeartbeat never throws and keeps its invariants', () => {
  fc.assert(
    fc.property(packet, (b) => {
      const hb = parseHeartbeat(b);
      if (!hb) return;
      assert.ok(hb.name && hb.name === hb.name.trim() && hb.name.length <= MAX_NAME);
      assert.ok(hb.map.length <= MAX_MAP && hb.build.length <= MAX_BUILD && printable(hb.name + hb.map + hb.build));
      assert.ok(hb.max <= MAX_PLAYERS && hb.players <= hb.max && hb.cookie.length === 8);
    }),
    { numRuns: runs * 5 },
  );
});

// A sequence of packets from four sources; a selector may put in a valid cookie or the first listing's token, and move
// the clock. No packet throws, an unproven one only ever gets a cookie no larger than itself, and the registry stays
// consistent and within its caps.
test('fuzz: UDP handling never throws or amplifies to unproven sources', () => {
  let acks = 0;
  const sources = [['203.0.113.5', 27920], ['203.0.113.5', 27921], ['198.51.100.7', 4000], ['::1', 5]] as const;
  const step = fc.record({ src: fc.nat(3), cookie: fc.boolean(), token: fc.boolean(), later: fc.nat(40_000), b: packet });
  fc.assert(
    fc.property(fc.array(step, { maxLength: 30 }), (steps) => {
      const { udp, reg, sent, clock } = testUdp({ maxPerIp: 2, maxListings: 3, ttlMs: 35_000, probeIntervalMs: 10_000 });
      const tokens: Buffer[] = [];
      for (const s of steps) {
        const [ip, port] = sources[s.src];
        const b = Buffer.from(s.b);
        if (parseHeartbeat(b) && s.cookie) udp.cookies.cookie(ip, port, clock.t).copy(b, cookieEnd(b) - 8);
        if (packetType(b) === MSG_GOODBYE && b.length >= 13 && s.token && tokens.length) tokens[0].copy(b, 5);
        const proven = packetType(b) === MSG_HEARTBEAT && !!parseHeartbeat(b) && udp.cookies.valid(ip, port, parseHeartbeat(b)!.cookie, clock.t);
        sent.length = 0;
        udp.handle(b, ip, port);
        for (const out of sent) {
          if (out.b[4] === 2) acks++;
          if (out.b[4] === 2) tokens.push(Buffer.from(out.b.subarray(11, 19)));
          if (!proven) assert.ok(packetType(out.b) === MSG_COOKIE && out.b.length <= b.length && out.ip === ip && out.port === port);
        }
        clock.t += s.later;
        udp.tick();
        const c = reg.counts();
        assert.ok(c.byAddr <= 3 && c.maxPerIp <= 2 && c.byProbe === c.byAddr && c.perIpTotal === c.byAddr);
      }
    }),
    { numRuns: runs / 4 },
  );
  assert.ok(acks > runs / 10, `only ${acks} acks: the fuzz rarely reaches a listing`);
});

// Where a heartbeat's cookie ends, so a valid one can be put in place.
function cookieEnd(b: Buffer): number {
  let at = 15;
  for (let i = 0; i < 3; i++) at += 1 + b[at];
  return at + 8;
}

test('fuzz: HTTP never fails on odd requests', async () => {
  const reg = new Registry(testCfg);
  const r = reg.heartbeat('203.0.113.5', 1, heartbeat({ name: 'x' }), Date.now())!;
  reg.probeReply('203.0.113.5', r.probe!.token, Date.now());
  const app = await buildHttp({ reg, trustProxy: ['127.0.0.1'], rateMax: 1e9 });
  await fc.assert(
    fc.asyncProperty(
      fc.constantFrom('GET', 'HEAD', 'POST', 'OPTIONS', 'DELETE'),
      fc.string({ maxLength: 40 }),
      fc.string({ maxLength: 60 }),
      async (method, path, xff) => {
        const res = await app.inject({ method: method as 'GET', url: `/${encodeURI(path)}`, headers: { 'x-forwarded-for': xff.replace(/[^\x20-\x7e]/g, '') } });
        assert.ok(res.statusCode < 500, `${method} /${path}: ${res.statusCode}`);
      },
    ),
    { numRuns: runs / 4 },
  );
});

test('fuzz: a valid heartbeat survives byte flips past its fields', () => {
  fc.assert(
    fc.property(fc.uint8Array({ maxLength: 40 }), (tail) => {
      const hb = heartbeat({ name: 'Sunday game' });
      assert.deepEqual(parseHeartbeat(Buffer.concat([encodeHeartbeat(hb), tail])), hb);
    }),
    { numRuns: runs },
  );
});
