import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { test } from 'node:test';
import pino from 'pino';
import { parseConfig, parseHostPort } from '../src/config.ts';
import { ipKey, IpRateLimit } from '../src/limit.ts';
import { makeLogger } from '../src/log.ts';

test('ipKey: IPv4, mapped IPv4, IPv6 /64', () => {
  for (const [ip, want] of [
    ['192.0.2.1', '192.0.2.1'],
    ['::ffff:192.0.2.1', '192.0.2.1'],
    ['2001:db8:1:2:3:4:5:6', '2001:db8:1:2::'],
    ['fe80::1%eth0', 'fe80::'],
  ]) {
    assert.equal(ipKey(ip), want, ip);
  }
});

test('rate limit: window, refill, one /64, bounded table', () => {
  const clock = { t: 1_000_000 };
  const l = new IpRateLimit(3, 1000, 1000, () => clock.t);
  assert.deepEqual([1, 2, 3, 4].map(() => l.allow('192.0.2.1')), [true, true, true, false]);
  clock.t += 1001;
  assert.ok(l.allow('192.0.2.1'), 'refilled');
  let v6 = 0;
  for (let i = 0; i < 100; i++) if (l.allow(`2001:db8::${i.toString(16)}`)) v6++;
  assert.equal(v6, 3, 'one /64 shares a window');
  for (let i = 0; i < 5000; i++) l.allow(`10.0.${i >> 8}.${i & 255}`);
  assert.ok(l.size <= 1000, `${l.size} IPs tracked`);
  assert.ok(l.allow('198.51.100.1'), 'a new client after a flood');
});

test('flags: Go style and defaults', () => {
  const c = parseConfig(['-udp', ':27950', '-http', '127.0.0.1:27951', '-heartbeat', '3s', '-probe-interval', '5s', '-max-per-ip', '20'])!;
  assert.deepEqual([c.udp, c.http, c.heartbeatS, c.probeIntervalMs, c.maxPerIp, c.maxListings, c.ttlMs],
    [{ host: '', port: 27950 }, { host: '127.0.0.1', port: 27951 }, 3, 5000, 20, 500, 35_000]);
  assert.deepEqual(parseConfig(['--probe', '[::1]:0'])?.http, { host: '127.0.0.1', port: 27900 });
  assert.equal(parseConfig(['-h']), undefined);
  for (const bad of [['-heartbeat', '0s'], ['-heartbeat', '1500ms'], ['-heartbeat', '121s'], ['-heartbeat', '40s'], ['-ttl', 'x'],
    ['-max-per-ip', '0'], ['-udp', '27950'], ['-key-file', 'k'], ['-deny', 'f'], ['-trusted-proxy', 'x'], ['extra']]) {
    assert.throws(() => parseConfig(bad), Error, bad.join(' '));
  }
  assert.deepEqual(parseHostPort('[2001:db8::1]:80'), { host: '2001:db8::1', port: 80 });
});

// A stuck output (a pipe nobody reads) blocks no caller: lines past the buffer are dropped.
test('logs never block', async () => {
  const reader = spawn('sleep', ['30'], { stdio: ['pipe', 'ignore', 'ignore'] });
  const fd = (reader.stdin as unknown as { _handle: { fd: number } })._handle.fd;
  const log = makeLogger(fd, 1 << 16);
  let dropped = 0;
  (log as unknown as Record<symbol, NodeJS.EventEmitter>)[pino.symbols.streamSym].on('drop', () => dropped++);
  const start = performance.now();
  for (let i = 0; i < 100_000; i++) log.info({ i }, 'listing added, a line long enough to fill the pipe quickly');
  assert.ok(performance.now() - start < 5000);
  assert.ok(dropped > 0, 'nothing dropped');
  reader.kill();
});
