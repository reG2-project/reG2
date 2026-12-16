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
const goldenCookie = Buffer.from([11, 12, 13, 14, 15, 16, 17, 18]);
const goldenToken = Buffer.from([31, 32, 33, 34, 35, 36, 37, 38]);
const goldenHeartbeat = heartbeat({
  nonce: 0x04030201,
  publicPort: 27920,
  players: 3,
  max: 6,
  flags: FLAG_PASSWORD | FLAG_PRIVATE | (1 << MODE_SHIFT),
  name: 'Sunday game',
  map: 'downtown-6p',
  build: 'v0.9.0-abc1234',
  cookie: goldenCookie,
});
const goldenAck = { nonce: 0x04030201, reachable: true, listed: false, interval: 10, token: goldenToken, ip: '203.0.113.5', port: 27920 };

test('golden vectors', () => {
  const golden = readGolden();
  assert.deepEqual(encodeHeartbeat(goldenHeartbeat), golden.heartbeat);
  assert.deepEqual(parseHeartbeat(golden.heartbeat), goldenHeartbeat);
  assert.deepEqual(encodeAck(goldenAck), golden.ack);
  assert.deepEqual(parseAck(golden.ack), goldenAck);
  assert.deepEqual(encodeCookie(0x04030201, goldenCookie), golden.cookie);
  assert.deepEqual(encodeToken(MSG_PROBE, goldenToken), golden.probe);
  assert.deepEqual(parseToken(golden.probereply, MSG_PROBE_REPLY), goldenToken);
  assert.deepEqual(parseToken(golden.goodbye, MSG_GOODBYE), goldenToken);
  assert.ok(golden.info.length > 0);
});

test('heartbeat parsing', () => {
  const sample = heartbeat({ nonce: 7, publicPort: 27920, players: 3, max: 6, name: 'Sunday game', map: 'downtown-6p', build: 'v0.9.0', cookie: goldenCookie });
  const packet = encodeHeartbeat(sample);
  assert.deepEqual(parseHeartbeat(Buffer.concat([packet, Buffer.from([1, 2, 3])])), sample, 'bytes past the cookie ignored');
  assert.equal(parseHeartbeat(packet.subarray(0, packet.length - 1)), undefined, 'cut cookie');
  assert.equal(parseHeartbeat(encodeHeartbeat(sample, 3))?.name, sample.name, 'a later version');
  assert.equal(parseHeartbeat(encodeHeartbeat(sample, 1)), undefined, 'version 1');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...sample, name: 'x'.repeat(33) })), undefined, 'name past 32');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...sample, map: 'x'.repeat(21) })), undefined, 'map past 20');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...sample, build: 'x'.repeat(41) })), undefined, 'build past 40');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...sample, name: 'a\x1bb\xffc' }))?.name, 'a?b?c');
  assert.equal(parseHeartbeat(encodeHeartbeat({ ...sample, name: '   ' })), undefined, 'blank name');
  const big = parseHeartbeat(encodeHeartbeat({ ...sample, name: '  padded ', players: 250, max: 255 }));
  assert.deepEqual([big?.name, big?.players, big?.max], ['padded', MAX_PLAYERS, MAX_PLAYERS]);
  assert.equal(parseHeartbeat(Buffer.from('ffff', 'hex')), undefined);
});

test('message sizes keep answers to unproven sources small', () => {
  const smallest = encodeHeartbeat(heartbeat({ name: 'g', map: '', build: '' }));
  assert.equal(smallest.length, MIN_HEARTBEAT);
  assert.ok(parseHeartbeat(smallest));
  assert.equal(parseHeartbeat(smallest.subarray(0, MIN_HEARTBEAT - 1)), undefined);
  assert.ok(COOKIE_SIZE < MIN_HEARTBEAT);
  assert.equal(encodeAck(goldenAck).length, ACK_SIZE);
  assert.equal(encodeToken(MSG_PROBE, goldenToken).length, PROBE_SIZE);
  assert.deepEqual(parseCookie(encodeCookie(9, goldenCookie)), { nonce: 9, cookie: goldenCookie });
  assert.equal(parseToken(encodeToken(MSG_GOODBYE, goldenToken).subarray(0, 12), MSG_GOODBYE), undefined, 'short goodbye');
});
