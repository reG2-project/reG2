import assert from 'node:assert/strict';
import { test } from 'node:test';
import { DenyList } from '../src/deny.ts';
import { Registry } from '../src/registry.ts';
import { FLAG_PASSWORD, FLAG_PRIVATE, MODE_SHIFT } from '../src/wire.ts';
import { heartbeat, testCfg } from './helpers.ts';

const T = 1_000_000;

// Registers a listing and answers its first probe.
function reachable(r: Registry, ip: string, port: number, h = heartbeat(), now = T) {
  const res = r.heartbeat(ip, port, h, now)!;
  r.probeReply(ip, res.probe!.token, now);
  return res;
}

test('expiry', () => {
  const r = new Registry(testCfg);
  const a = r.heartbeat('203.0.113.5', 27920, heartbeat(), T)!;
  assert.ok(a.probe);
  const b = r.heartbeat('203.0.113.5', 27920, heartbeat({ players: 2 }), T + 20_000)!;
  assert.ok(b.ack.token.equals(a.ack.token) && !b.probe, 'a refresh keeps the token and does not probe again');
  r.tick(T + 50_000);
  assert.equal(r.size, 1);
  r.tick(T + 55_000);
  assert.deepEqual(r.counts(), { byAddr: 0, byProbe: 0, perIp: 0, perIpTotal: 0, maxPerIp: 0 });
});

test('caps: per IP and in all', () => {
  const r = new Registry(testCfg);
  assert.ok(r.heartbeat('203.0.113.5', 1, heartbeat(), T) && r.heartbeat('203.0.113.5', 2, heartbeat(), T));
  assert.equal(r.heartbeat('203.0.113.5', 3, heartbeat(), T), undefined, 'third from one IP');
  assert.ok(r.heartbeat('198.51.100.1', 1, heartbeat(), T));
  assert.equal(r.heartbeat('198.51.100.2', 1, heartbeat(), T), undefined, 'past the total');
  assert.ok(r.heartbeat('203.0.113.5', 1, heartbeat(), T), 'a refresh at the cap');
});

test('reachable until two probes in a row go unanswered', () => {
  const r = new Registry(testCfg);
  assert.equal(r.probeReply('203.0.113.5', Buffer.alloc(8), T), false);
  const first = r.heartbeat('203.0.113.5', 27920, heartbeat(), T)!;
  assert.equal(r.list(T).length, 0, 'not listed before a reply');
  assert.ok(r.probeReply('203.0.113.5', first.probe!.token, T), 'a reply from another port of the IP');
  assert.equal(r.list(T)[0]?.address, '203.0.113.5:27920');
  let reachableAt = 0;
  for (let s = 10; s <= 70; s += 10) {
    const t = T + s * 1000;
    if (r.heartbeat('203.0.113.5', 27920, heartbeat(), t)?.ack.reachable) reachableAt = s;
    r.tick(t);
  }
  assert.equal(reachableAt, 60, 'reachable through one missed probe, not two');
  assert.equal(r.list(T + 70_000).length, 0);
});

test('private servers are probed but never listed', () => {
  const r = new Registry(testCfg);
  const res = reachable(r, '203.0.113.5', 1, heartbeat({ flags: FLAG_PRIVATE }));
  assert.ok(res.probe);
  assert.equal(r.list(T).length, 0);
  assert.ok(r.heartbeat('203.0.113.5', 1, heartbeat({ flags: FLAG_PRIVATE }), T)!.ack.reachable);
});

// A server whose router mapped another port (UPnP) is probed and listed at that port; a change of it probes again and
// drops the reachability.
test('public port', () => {
  const r = new Registry(testCfg);
  const res = reachable(r, '203.0.113.5', 51234, heartbeat({ publicPort: 37641 }));
  assert.deepEqual([res.probe!.port, res.ack.port], [37641, 37641]);
  assert.equal(r.list(T)[0].address, '203.0.113.5:37641');
  assert.equal(r.heartbeat('203.0.113.5', 51234, heartbeat({ publicPort: 37641 }), T + 1000)!.probe, undefined);
  const moved = r.heartbeat('203.0.113.5', 51234, heartbeat(), T + 2000)!;
  assert.equal(moved.probe?.port, 51234);
  assert.ok(!moved.ack.reachable && r.list(T + 2000).length === 0);
});

test('goodbye', () => {
  const r = new Registry(testCfg);
  const { ack } = reachable(r, '203.0.113.5', 1);
  assert.ok(!r.goodbye('203.0.113.5', 1, Buffer.alloc(8)) && !r.goodbye('203.0.113.5', 2, ack.token));
  assert.ok(r.goodbye('203.0.113.5', 1, ack.token));
  assert.equal(r.counts().perIp, 0);
});

test('list: fields, fullest first', () => {
  const r = new Registry({ ...testCfg, maxListings: 10 });
  reachable(r, '203.0.113.5', 1, heartbeat({ name: 'small', players: 1, max: 4, flags: 2 << MODE_SHIFT, build: 'v1' }));
  reachable(r, '203.0.113.6', 2, heartbeat({ name: 'big', players: 5, max: 6, flags: FLAG_PASSWORD | (1 << MODE_SHIFT), map: 'downtown' }));
  r.heartbeat('203.0.113.7', 3, heartbeat({ name: 'unreachable', players: 9, max: 10 }), T);
  assert.deepEqual(r.list(T), [
    { name: 'big', map: 'downtown', players: 5, max: 6, version: 'b', mode: 'frags', password: true, address: '203.0.113.6:2' },
    { name: 'small', map: 'm', players: 1, max: 4, version: 'v1', mode: 'points', password: false, address: '203.0.113.5:1' },
  ]);
});

test('deny list', () => {
  const d = new DenyList('# comment\n\n198.51.100.0/24\n203.0.113.9\nBadWord\n1.2.3.4/99\n::1\n');
  assert.deepEqual([d.prefixes, d.words], [3, ['badword', '1.2.3.4/99']]);
  assert.ok(d.denied('198.51.100.77', 'x') && d.denied('203.0.113.9', 'x') && d.denied('192.0.2.1', 'a BADWORD game'));
  assert.ok(!d.denied('203.0.113.10', 'fine'));
  const r = new Registry(testCfg);
  r.heartbeat('192.0.2.1', 1, heartbeat({ name: 'my badword' }), T);
  assert.equal(r.size, 1);
  r.setDeny(d);
  assert.equal(r.size, 0, 'dropped when the list comes');
  assert.equal(r.heartbeat('198.51.100.1', 1, heartbeat(), T), undefined);
});
