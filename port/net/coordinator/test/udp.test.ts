import assert from 'node:assert/strict';
import { test } from 'node:test';
import { COOKIE_SLICE_MS, CookieJar } from '../src/cookie.ts';
import { encodeToken, MSG_ACK, MSG_COOKIE, MSG_GOODBYE, MSG_PROBE, MSG_PROBE_REPLY, packetType } from '../src/wire.ts';
import { encodeHeartbeat, heartbeat, parseAck, parseCookie, testUdp } from './helpers.ts';

const IP = '203.0.113.5';

test('cookie: valid this minute and the next, for its address and key only', () => {
  const jar = new CookieJar();
  const now = 1_000_000_000;
  const cookie = jar.cookie(IP, 27920, now);
  assert.ok(jar.valid(IP, 27920, cookie, now) && jar.valid(IP, 27920, cookie, now + COOKIE_SLICE_MS));
  assert.ok(!jar.valid(IP, 27920, cookie, now + 3 * COOKIE_SLICE_MS), 'old cookie');
  assert.ok(!jar.valid(IP, 27921, cookie, now) && !jar.valid('203.0.113.6', 27920, cookie, now), 'another address');
  assert.ok(!jar.valid(IP, 27920, Buffer.alloc(8), now) && !new CookieJar().valid(IP, 27920, cookie, now), 'another key');
});

// A heartbeat spoofed from a victim's address, with a public port at the victim's game server, gets the victim a
// cookie no larger than the heartbeat and nothing else: no listing, no probe.
test('spoofed heartbeat: a cookie only', () => {
  const { udp, registry, sent, clock } = testUdp();
  const baseHeartbeat = heartbeat({ nonce: 5, publicPort: 27920, name: 'Fake game' });
  const sizes: number[] = [];
  for (const cookie of [Buffer.alloc(8), Buffer.from([1, 2, 3, 4, 5, 6, 7, 8]), udp.cookies.cookie('127.0.0.1', 1, clock.time)]) {
    const packet = encodeHeartbeat({ ...baseHeartbeat, cookie });
    sizes.push(packet.length);
    udp.handle(packet, IP, 4000);
  }
  assert.equal(sent.length, 3);
  sent.forEach((message, index) => {
    assert.equal(packetType(message.packet), MSG_COOKIE);
    assert.ok(message.packet.length <= sizes[index] && !message.probe && message.ip === IP && message.port === 4000);
  });
  assert.equal(registry.size, 0);
  udp.handle(encodeHeartbeat({ ...baseHeartbeat, cookie: parseCookie(sent[0].packet)!.cookie }), IP, 4000);
  assert.equal(registry.size, 1, 'listed with its cookie');
});

test('spoofed flood from many sources lists nothing', () => {
  const { udp, registry } = testUdp();
  for (let i = 0; i < 6000; i++) {
    const cookie = Buffer.from([i & 255, i >> 8, 0, 0, 0, 0, 0, 0]);
    udp.handle(encodeHeartbeat(heartbeat({ name: 'Flood', cookie })), `10.1.${i >> 8}.${i & 255}`, 9);
  }
  assert.equal(registry.size, 0);
});

// Junk "from" a server's IP can't spend its heartbeats' budget, and they get the next cookie while theirs is still
// valid, so the flood never stops them.
test('a flood from a server IP does not starve its heartbeats', () => {
  const { udp, sent, clock } = testUdp();
  for (let i = 0; i < 1000; i++) {
    udp.handle(Buffer.from([0]), IP, 9);
    udp.handle(encodeHeartbeat(heartbeat({ name: 'junk' })), IP, 9);
  }
  sent.length = 0;
  udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie(IP, 27920, clock.time - COOKIE_SLICE_MS) })), IP, 27920);
  assert.deepEqual(sent.map((message) => packetType(message.packet)).sort(), [MSG_ACK, MSG_PROBE, MSG_COOKIE].sort());
  assert.ok(udp.cookies.current(IP, 27920, parseCookie(sent.find((message) => packetType(message.packet) === MSG_COOKIE)!.packet)!.cookie, clock.time));
});

// Heartbeats spoofed from a server's IP, even from its own port, can't keep it from getting its first cookie.
test('unproven heartbeats always get a cookie', () => {
  const { udp, registry, sent } = testUdp();
  for (let i = 0; i < 100; i++) udp.handle(encodeHeartbeat(heartbeat({ name: 'spoofed' })), IP, 27920);
  sent.length = 0;
  udp.handle(encodeHeartbeat(heartbeat({ nonce: 7 })), IP, 27920);
  const cookie = parseCookie(sent[0].packet)!;
  assert.equal(cookie.nonce, 7);
  udp.handle(encodeHeartbeat(heartbeat({ cookie: cookie.cookie })), IP, 27920);
  assert.equal(registry.size, 1);
});

test('limits: acks per IP, goodbyes per ip:port', () => {
  const { udp, registry, sent, clock } = testUdp();
  for (let i = 0; i < 100; i++) udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie(IP, 27920, clock.time) })), IP, 27920);
  assert.equal(sent.filter((message) => packetType(message.packet) === MSG_ACK).length, 20, 'acks to one IP per window');
  const token = parseAck(sent.find((message) => packetType(message.packet) === MSG_ACK)!.packet)!.token;
  for (let i = 0; i < 100; i++) udp.handle(encodeToken(MSG_GOODBYE, Buffer.alloc(8)), IP, 1000 + i);
  udp.handle(encodeToken(MSG_GOODBYE, token), IP, 27920);
  assert.equal(registry.size, 0, 'goodbyes from other ports of the IP spend nothing');
  clock.time += 2500;
  sent.length = 0;
  udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie(IP, 27920, clock.time) })), IP, 27920);
  const newToken = parseAck(sent.find((message) => packetType(message.packet) === MSG_ACK)!.packet)!.token;
  for (let i = 0; i < 20; i++) udp.handle(encodeToken(MSG_GOODBYE, Buffer.alloc(8)), IP, 27920);
  udp.handle(encodeToken(MSG_GOODBYE, newToken), IP, 27920);
  assert.equal(registry.size, 1, 'goodbyes to one ip:port per window');
});

// The ack carries the public address the coordinator sees and the listing state; the first probe goes with it, from
// the probe socket, to the public port.
test('ack, first probe and reachability', () => {
  const { udp, sent, clock } = testUdp();
  const beat = (flags = 0) => {
    sent.length = 0;
    udp.handle(encodeHeartbeat(heartbeat({ nonce: 9, publicPort: 37641, flags, cookie: udp.cookies.cookie(IP, 51234, clock.time) })), IP, 51234);
    return parseAck(sent.find((message) => packetType(message.packet) === MSG_ACK)!.packet)!;
  };
  let ack = beat();
  assert.deepEqual([ack.nonce, ack.reachable, ack.listed, ack.interval, ack.ip, ack.port], [9, false, false, 10, IP, 37641]);
  const probe = sent.find((message) => message.probe)!;
  assert.deepEqual([packetType(probe.packet), probe.ip, probe.port], [MSG_PROBE, IP, 37641]);
  const reply = Buffer.from(probe.packet);
  reply[4] = MSG_PROBE_REPLY;
  udp.handleProbeReply(reply, '198.51.100.9');
  assert.equal(beat().reachable, false, 'reply from another IP');
  udp.handleProbeReply(reply, IP);
  ack = beat();
  assert.ok(ack.reachable && ack.listed);
  assert.equal(sent.some((message) => message.probe), false, 'no new probe on a refresh');
  ack = beat(2);
  assert.ok(ack.reachable && !ack.listed, 'private: reachable, not listed');
});

test('goodbye with the token drops the listing', () => {
  const { udp, registry, sent, clock } = testUdp();
  udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie(IP, 27920, clock.time) })), IP, 27920);
  const token = parseAck(sent.find((message) => packetType(message.packet) === MSG_ACK)!.packet)!.token;
  udp.handle(encodeToken(MSG_GOODBYE, Buffer.alloc(8)), IP, 27920);
  udp.handle(encodeToken(MSG_GOODBYE, token), IP, 27921);
  assert.equal(registry.size, 1, 'wrong token or source');
  udp.handle(encodeToken(MSG_GOODBYE, token), IP, 27920);
  assert.equal(registry.size, 0);
});

test('tick sends the probes due and expires silent listings', () => {
  const { udp, registry, sent, clock } = testUdp({ probeIntervalMs: 5000, ttlMs: 12_000 });
  udp.handle(encodeHeartbeat(heartbeat({ cookie: udp.cookies.cookie(IP, 27920, clock.time) })), IP, 27920);
  sent.length = 0;
  clock.time += 5000;
  udp.tick();
  assert.equal(sent.filter((message) => message.probe).length, 1);
  clock.time += 7000;
  udp.tick();
  assert.equal(registry.size, 0);
});
