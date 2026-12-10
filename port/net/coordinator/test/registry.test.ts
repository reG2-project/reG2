import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Registry } from '../src/registry.ts';
import { FLAG_PASSWORD, FLAG_PRIVATE, MODE_SHIFT } from '../src/wire.ts';
import { heartbeat, testCfg } from './helpers.ts';

const T = 1_000_000;

// Registers a listing and answers its first probe.
function reachable(registry: Registry, ip: string, port: number, beat = heartbeat(), now = T) {
  const result = registry.heartbeat(ip, port, beat, now)!;
  registry.probeReply(ip, result.probe!.token, now);
  return result;
}

test('expiry', () => {
  const registry = new Registry(testCfg);
  const first = registry.heartbeat('203.0.113.5', 27920, heartbeat(), T)!;
  assert.ok(first.probe);
  const second = registry.heartbeat('203.0.113.5', 27920, heartbeat({ players: 2 }), T + 20_000)!;
  assert.ok(second.ack.token.equals(first.ack.token) && !second.probe, 'a refresh keeps the token and does not probe again');
  registry.tick(T + 50_000);
  assert.equal(registry.size, 1);
  registry.tick(T + 55_000);
  assert.deepEqual(registry.counts(), { byAddress: 0, byProbe: 0, maxPerIp: 0 });
});

test('caps: per IP and in all', () => {
  const registry = new Registry(testCfg);
  assert.ok(reachable(registry, '203.0.113.5', 1) && reachable(registry, '203.0.113.5', 2));
  assert.equal(registry.heartbeat('203.0.113.5', 3, heartbeat(), T), undefined, 'third from one IP');
  reachable(registry, '198.51.100.1', 1);
  assert.equal(registry.heartbeat('198.51.100.2', 1, heartbeat(), T), undefined, 'past the total');
  assert.ok(registry.heartbeat('203.0.113.5', 1, heartbeat(), T), 'a refresh at the cap');
});

// Private or unreachable listings can't fill the registry: when full, a new one replaces the oldest of them, and the
// listings GET /servers shows stay.
test('full: a new listing replaces the oldest unlisted one', () => {
  const registry = new Registry({ ...testCfg, maxListings: 4 });
  reachable(registry, '198.51.100.1', 1);
  registry.heartbeat('198.51.100.2', 1, heartbeat(), T);
  reachable(registry, '198.51.100.3', 1, heartbeat({ flags: FLAG_PRIVATE }));
  reachable(registry, '198.51.100.4', 1);
  assert.ok(registry.heartbeat('203.0.113.5', 1, heartbeat(), T + 1000), 'replaces the unreachable one');
  assert.deepEqual(registry.list(T + 1000).map((entry) => entry.address), ['198.51.100.1:1', '198.51.100.4:1']);
  assert.ok(registry.heartbeat('203.0.113.6', 1, heartbeat(), T + 2000), 'replaces the private one');
  const newest = registry.heartbeat('203.0.113.7', 1, heartbeat(), T + 3000)!;
  assert.ok(newest, 'replaces the oldest new one');
  const back = registry.heartbeat('198.51.100.2', 1, heartbeat({ players: 1 }), T + 3000)!;
  assert.ok(back && !back.ack.reachable, 'back, replacing another');
  assert.equal(registry.size, 4);
  assert.deepEqual(registry.list(T + 3000).map((entry) => entry.address), ['198.51.100.1:1', '198.51.100.4:1']);
  assert.deepEqual(registry.counts(), { byAddress: 4, byProbe: 4, maxPerIp: 1 });
  registry.probeReply('203.0.113.7', newest.probe!.token, T + 3000);
  registry.probeReply('198.51.100.2', back.probe!.token, T + 3000);
  assert.equal(registry.heartbeat('203.0.113.8', 1, heartbeat(), T + 3000), undefined, 'every listing shown: refused');
});

test('reachable until two probes in a row go unanswered', () => {
  const registry = new Registry(testCfg);
  assert.equal(registry.probeReply('203.0.113.5', Buffer.alloc(8), T), false);
  const first = registry.heartbeat('203.0.113.5', 27920, heartbeat(), T)!;
  assert.equal(registry.list(T).length, 0, 'not listed before a reply');
  assert.ok(registry.probeReply('203.0.113.5', first.probe!.token, T), 'a reply from another port of the IP');
  assert.equal(registry.list(T)[0]?.address, '203.0.113.5:27920');
  let reachableAt = 0;
  for (let seconds = 10; seconds <= 70; seconds += 10) {
    const time = T + seconds * 1000;
    if (registry.heartbeat('203.0.113.5', 27920, heartbeat(), time)?.ack.reachable) reachableAt = seconds;
    registry.tick(time);
  }
  assert.equal(reachableAt, 60, 'reachable through one missed probe, not two');
  assert.equal(registry.list(T + 70_000).length, 0);
});

test('private servers are probed but never listed', () => {
  const registry = new Registry(testCfg);
  const result = reachable(registry, '203.0.113.5', 1, heartbeat({ flags: FLAG_PRIVATE }));
  assert.ok(result.probe);
  assert.equal(registry.list(T).length, 0);
  assert.ok(registry.heartbeat('203.0.113.5', 1, heartbeat({ flags: FLAG_PRIVATE }), T)!.ack.reachable);
});

// A server whose router mapped another port (UPnP) is probed and listed at that port; a change of it probes again and
// drops the reachability.
test('public port', () => {
  const registry = new Registry(testCfg);
  const result = reachable(registry, '203.0.113.5', 51234, heartbeat({ publicPort: 37641 }));
  assert.deepEqual([result.probe!.port, result.ack.port], [37641, 37641]);
  assert.equal(registry.list(T)[0].address, '203.0.113.5:37641');
  assert.equal(registry.heartbeat('203.0.113.5', 51234, heartbeat({ publicPort: 37641 }), T + 1000)!.probe, undefined);
  const moved = registry.heartbeat('203.0.113.5', 51234, heartbeat(), T + 2000)!;
  assert.equal(moved.probe?.port, 51234);
  assert.ok(!moved.ack.reachable && registry.list(T + 2000).length === 0);
});

test('goodbye', () => {
  const registry = new Registry(testCfg);
  const { ack } = reachable(registry, '203.0.113.5', 1);
  assert.ok(!registry.goodbye('203.0.113.5', 1, Buffer.alloc(8)) && !registry.goodbye('203.0.113.5', 2, ack.token));
  assert.ok(registry.goodbye('203.0.113.5', 1, ack.token));
  assert.equal(registry.size, 0);
});

test('list: fields, fullest first', () => {
  const registry = new Registry({ ...testCfg, maxListings: 10 });
  reachable(registry, '203.0.113.5', 1, heartbeat({ name: 'small', players: 1, max: 4, flags: 2 << MODE_SHIFT, build: 'v1' }));
  reachable(registry, '203.0.113.6', 2, heartbeat({ name: 'big', players: 5, max: 6, flags: FLAG_PASSWORD | (1 << MODE_SHIFT), map: 'downtown' }));
  registry.heartbeat('203.0.113.7', 3, heartbeat({ name: 'unreachable', players: 9, max: 10 }), T);
  assert.deepEqual(registry.list(T), [
    { name: 'big', map: 'downtown', players: 5, max: 6, version: 'b', mode: 'frags', password: true, address: '203.0.113.6:2' },
    { name: 'small', map: 'm', players: 1, max: 4, version: 'v1', mode: 'points', password: false, address: '203.0.113.5:1' },
  ]);
});
