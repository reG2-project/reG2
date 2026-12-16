import assert from 'node:assert/strict';
import { test } from 'node:test';
import { parseConfig, parseHostPort } from '../src/config.ts';
import { IpRateLimit } from '../src/limit.ts';

test('rate limit: window, refill, bounded table', () => {
  const clock = { time: 1_000_000 };
  const limit = new IpRateLimit(3, 1000, 1000, () => clock.time);
  assert.deepEqual([1, 2, 3, 4].map(() => limit.allow('192.0.2.1')), [true, true, true, false]);
  clock.time += 1001;
  assert.ok(limit.allow('192.0.2.1'), 'refilled');
  for (let i = 0; i < 5000; i++) limit.allow(`10.0.${i >> 8}.${i & 255}`);
  assert.ok(limit.size <= 1000, `${limit.size} IPs tracked`);
  assert.ok(limit.allow('198.51.100.1'), 'a new client after a flood');
});

test('flags and defaults', () => {
  const config = parseConfig(['--udp', ':27950', '--http', '127.0.0.1:27951', '--heartbeat', '3s', '--probe-interval', '5s', '--max-per-ip', '20'], { silent: true });
  assert.deepEqual([config.udp, config.http, config.heartbeatS, config.probeIntervalMs, config.maxPerIp, config.maxListings, config.ttlMs],
    [{ host: '', port: 27950 }, { host: '127.0.0.1', port: 27951 }, 3, 5000, 20, 500, 35_000]);
  assert.deepEqual(parseConfig(['--probe', '[::1]:0'], { silent: true }).probe, { host: '::1', port: 0 });
  assert.throws(() => parseConfig(['--help'], { silent: true }), { code: 'commander.helpDisplayed' });
  for (const bad of [['--heartbeat', '0s'], ['--heartbeat', '1500ms'], ['--heartbeat', '121s'], ['--heartbeat', '40s'], ['--ttl', 'x'],
    ['--max-per-ip', '0'], ['--max-per-ip', '2.5'], ['--udp', '27950'], ['--udp', 'host:99999'], ['--udp', 'a:1/x'], ['--unknown', 'x'], ['extra']]) {
    assert.throws(() => parseConfig(bad, { silent: true }), Error, bad.join(' '));
  }
  assert.deepEqual(parseHostPort('[2001:db8::1]:80'), { host: '2001:db8::1', port: 80 });
});
