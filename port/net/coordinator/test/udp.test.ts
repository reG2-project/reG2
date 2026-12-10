import assert from 'node:assert/strict';
import { test } from 'node:test';
import { COOKIE_SLICE_MS, CookieJar } from '../src/cookie.ts';
import { encodeToken, MSG_ACK, MSG_COOKIE, MSG_GOODBYE, MSG_PROBE, MSG_PROBE_REPLY, packetType } from '../src/wire.ts';
import { encodeHeartbeat, heartbeat, parseAck, parseCookie, testUdp } from './helpers.ts';

const IP = '203.0.113.5';

test('cookie: valid this minute and the next, for its address and key only', () => {
  const j = new CookieJar();
  const now = 1_000_000_000;
  const c = j.cookie(IP, 27920, now);
  assert.ok(j.valid(IP, 27920, c, now) && j.valid(IP, 27920, c, now + COOKIE_SLICE_MS));
  assert.ok(!j.valid(IP, 27920, c, now + 3 * COOKIE_SLICE_MS), 'old cookie');
  assert.ok(!j.valid(IP, 27921, c, now) && !j.valid('203.0.113.6', 27920, c, now), 'another address');
  assert.ok(!j.valid(IP, 27920, Buffer.alloc(8), now) && !new CookieJar().valid(IP, 27920, c, now), 'another key');
});

// A heartbeat spoofed from a victim's address, with a public port at the victim's game server, gets the victim a
// cookie no larger than the heartbeat and nothing else: no listing, no probe.
test('spoofed heartbeat: a cookie only', () => {
  const { udp, reg, sent, clock } = testUdp();
  const hb = heartbeat({ nonce: 5, publicPort: 27920, name: 'Fake game' });
  const sizes: number[] = [];
  for (const cookie of [Buffer.alloc(8), Buffer.from([1, 2, 3, 4, 5, 6, 7, 8]), udp.cookies.cookie('127.0.0.1', 1, clock.t)]) {
    const b = encodeHeartbeat({ ...hb, cookie });
    sizes.push(b.length);
    udp.handle(b, IP, 4000);
  }
  assert.equal(sent.length, 3);
  sent.forEach((s, i) => {
    assert.equal(packetType(s.b), MSG_COOKIE);
    assert.ok(s.b.length <= sizes[i] && !s.probe && s.ip === IP && s.port === 4000);
  });
  assert.equal(reg.size, 0);
  udp.handle(encodeHeartbeat({ ...hb, cookie: parseCookie(sent[0].b)!.cookie }), IP, 4000);
  assert.equal(reg.size, 1, 'listed with its cookie');
});

test('spoofed flood from many sources lists nothing', () => {
  const { udp, reg } = testUdp();
  for (let i = 0; i < 6000; i++) {
    const cookie = Buffer.from([i & 255, i >> 8, 0, 0, 0, 0, 0, 0]);
    udp.handle(encodeHeartbeat(heartbeat({ name: 'Flood', cookie })), `10.1.${i >> 8}.${i & 255}`, 9);
  }
  assert.equal(reg.size, 0);
});

test('IPv6 heartbeats are refused', () => {
  const { udp, reg, sent, clock } = testUdp();
  udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie('::1', 27920, clock.t) })), '::1', 27920);
  assert.equal(reg.size + sent.length, 0);
});

// Junk "from" a server's IP spends that IP's unproven budget only: heartbeats with a valid cookie keep their own, and
// get the next cookie while theirs is still valid, so the flood never stops them.
test('a flood from a server IP does not starve its heartbeats', () => {
  const { udp, sent, clock } = testUdp();
  for (let i = 0; i < 1000; i++) {
    udp.handle(Buffer.from([0]), IP, 9);
    udp.handle(encodeHeartbeat(heartbeat({ name: 'junk' })), IP, 9);
  }
  sent.length = 0;
  udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie(IP, 27920, clock.t - COOKIE_SLICE_MS) })), IP, 27920);
  assert.deepEqual(sent.map((s) => packetType(s.b)).sort(), [MSG_ACK, MSG_PROBE, MSG_COOKIE].sort());
  assert.ok(udp.cookies.current(IP, 27920, parseCookie(sent.find((s) => packetType(s.b) === MSG_COOKIE)!.b)!.cookie, clock.t));
});

test('per-IP limits: unproven and proven budgets', () => {
  const { udp, sent, clock } = testUdp();
  for (let i = 0; i < 100; i++) udp.handle(encodeHeartbeat(heartbeat()), IP, 1000 + i);
  assert.equal(sent.length, 20, 'cookies to one IP per window');
  clock.t += 2000;
  sent.length = 0;
  for (let i = 0; i < 100; i++) udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie(IP, 27920, clock.t) })), IP, 27920);
  assert.equal(sent.filter((s) => packetType(s.b) === MSG_ACK).length, 20, 'acks to one IP per window');
});

// The ack carries the public address the coordinator sees and the listing state; the first probe goes with it, from
// the probe socket, to the public port.
test('ack, first probe and reachability', () => {
  const { udp, sent, clock } = testUdp();
  const beat = (flags = 0) => {
    sent.length = 0;
    udp.handle(encodeHeartbeat(heartbeat({ nonce: 9, publicPort: 37641, flags, cookie: udp.cookies.cookie(IP, 51234, clock.t) })), IP, 51234);
    return parseAck(sent.find((s) => packetType(s.b) === MSG_ACK)!.b)!;
  };
  let a = beat();
  assert.deepEqual([a.nonce, a.reachable, a.listed, a.interval, a.ip, a.port], [9, false, false, 10, IP, 37641]);
  const probe = sent.find((s) => s.probe)!;
  assert.deepEqual([packetType(probe.b), probe.ip, probe.port], [MSG_PROBE, IP, 37641]);
  const reply = Buffer.from(probe.b);
  reply[4] = MSG_PROBE_REPLY;
  udp.handleProbeReply(reply, '198.51.100.9');
  assert.equal(beat().reachable, false, 'reply from another IP');
  udp.handleProbeReply(reply, IP);
  a = beat();
  assert.ok(a.reachable && a.listed);
  assert.equal(sent.some((s) => s.probe), false, 'no new probe on a refresh');
  a = beat(2);
  assert.ok(a.reachable && !a.listed, 'private: reachable, not listed');
});

test('goodbye with the token drops the listing', () => {
  const { udp, reg, sent, clock } = testUdp();
  udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie(IP, 27920, clock.t) })), IP, 27920);
  const token = parseAck(sent.find((s) => packetType(s.b) === MSG_ACK)!.b)!.token;
  udp.handle(encodeToken(MSG_GOODBYE, Buffer.alloc(8)), IP, 27920);
  udp.handle(encodeToken(MSG_GOODBYE, token), IP, 27921);
  assert.equal(reg.size, 1, 'wrong token or source');
  udp.handle(encodeToken(MSG_GOODBYE, token), IP, 27920);
  assert.equal(reg.size, 0);
});

test('tick sends the probes due and expires silent listings', () => {
  const { udp, reg, sent, clock } = testUdp({ probeIntervalMs: 5000, ttlMs: 12_000 });
  udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie(IP, 27920, clock.t) })), IP, 27920);
  sent.length = 0;
  clock.t += 5000;
  udp.tick();
  assert.equal(sent.filter((s) => s.probe).length, 1);
  clock.t += 7000;
  udp.tick();
  assert.equal(reg.size, 0);
});
