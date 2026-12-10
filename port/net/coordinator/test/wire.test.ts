import assert from 'node:assert/strict';
import { test } from 'node:test';
import {
  ACK_SIZE,
  COOKIE_SIZE,
  encodeAck,
  encodeCookie,
  encodeToken,
  FLAG_PASSWORD,
  FLAG_PRIVATE,
  MAX_PLAYERS,
  MIN_HEARTBEAT,
  MODE_SHIFT,
  MSG_GOODBYE,
  MSG_PROBE,
  MSG_PROBE_REPLY,
  parseHeartbeat,
  parseToken,
  PROBE_SIZE,
} from '../src/wire.ts';
import { encodeHeartbeat, heartbeat, parseAck, parseCookie, readGolden } from './helpers.ts';

// The fixed inputs of the golden vectors, as in the Go tests and tests/test_coordinator.cpp.
const gCookie = Buffer.from([11, 12, 13, 14, 15, 16, 17, 18]);
const gToken = Buffer.from([31, 32, 33, 34, 35, 36, 37, 38]);
const gHB = heartbeat({
  nonce: 0x04030201,
  publicPort: 27920,
  players: 3,
  max: 6,
  flags: FLAG_PASSWORD | FLAG_PRIVATE | (1 << MODE_SHIFT),
  name: 'Sunday game',
  map: 'downtown-6p',
  build: 'v0.9.0-abc1234',
  cookie: gCookie,
});
const gAck = { nonce: 0x04030201, reachable: true, listed: false, interval: 10, token: gToken, ip: '203.0.113.5', port: 27920 };

test('golden vectors', () => {
  const g = readGolden();
  assert.deepEqual(encodeHeartbeat(gHB), g.heartbeat);
  assert.deepEqual(parseHeartbeat(g.heartbeat), gHB);
  assert.deepEqual(encodeAck(gAck), g.ack);
  assert.deepEqual(parseAck(g.ack), gAck);
  assert.deepEqual(encodeCookie(0x04030201, gCookie), g.cookie);
  assert.deepEqual(encodeToken(MSG_PROBE, gToken), g.probe);
  assert.deepEqual(parseToken(g.probereply, MSG_PROBE_REPLY), gToken);
  assert.deepEqual(parseToken(g.goodbye, MSG_GOODBYE), gToken);
  assert.ok(g.info.length > 0);
});

test('heartbeat parsing', () => {
  const hb = heartbeat({ nonce: 7, publicPort: 27920, players: 3, max: 6, name: 'Sunday game', map: 'downtown-6p', build: 'v0.9.0', cookie: gCookie });
  const b = encodeHeartbeat(hb);
  assert.deepEqual(parseHeartbeat(Buffer.concat([b, Buffer.from([1, 2, 3])])), hb, 'bytes past the cookie ignored');
  assert.equal(parseHeartbeat(b.subarray(0, b.length - 1)), undefined, 'cut cookie');
  assert.equal(parseHeartbeat(encodeHeartbeat(hb, 3))?.name, hb.name, 'a later version');
  assert.equal(parseHeartbeat(encodeHeartbeat(hb, 1)), undefined, 'version 1');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...hb, name: 'x'.repeat(33) })), undefined, 'name past 32');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...hb, map: 'x'.repeat(21) })), undefined, 'map past 20');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...hb, build: 'x'.repeat(41) })), undefined, 'build past 40');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...hb, name: 'a\x1bb\xffc' }))?.name, 'a?b?c');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...hb, name: '   ' })), undefined, 'blank name');
  const big = parseHeartbeat(encodeHeartbeat({ ...hb, name: '  padded ', players: 250, max: 255 }));
  assert.deepEqual([big?.name, big?.players, big?.max], ['padded', MAX_PLAYERS, MAX_PLAYERS]);
  assert.equal(parseHeartbeat(Buffer.from('ffff', 'hex')), undefined);
});

test('message sizes keep answers to unproven sources small', () => {
  const smallest = encodeHeartbeat(heartbeat({ name: 'g', map: '', build: '' }));
  assert.equal(smallest.length, MIN_HEARTBEAT);
  assert.ok(parseHeartbeat(smallest));
  assert.equal(parseHeartbeat(smallest.subarray(0, MIN_HEARTBEAT - 1)), undefined);
  assert.ok(COOKIE_SIZE < MIN_HEARTBEAT);
  assert.equal(encodeAck(gAck).length, ACK_SIZE);
  assert.equal(encodeToken(MSG_PROBE, gToken).length, PROBE_SIZE);
  assert.deepEqual(parseCookie(encodeCookie(9, gCookie)), { nonce: 9, cookie: gCookie });
  assert.equal(parseToken(encodeToken(MSG_GOODBYE, gToken).subarray(0, 12), MSG_GOODBYE), undefined, 'short goodbye');
});
