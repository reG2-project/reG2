import assert from 'node:assert/strict';
import { test } from 'node:test';
import { buildHttp } from '../src/http.ts';
import { Registry } from '../src/registry.ts';
import { heartbeat, testCfg } from './helpers.ts';

async function setup(rateMax = 1000) {
  const clock = { t: 1_000_000 };
  const reg = new Registry({ ...testCfg, maxListings: 10 });
  const app = await buildHttp({ reg, trustProxy: ['127.0.0.1'], now: () => clock.t, rateMax });
  const list = (h: Record<string, string> = {}, remoteAddress = '127.0.0.1') =>
    app.inject({ method: 'GET', url: '/servers', headers: h, remoteAddress });
  const add = (ip: string, players: number) => {
    const r = reg.heartbeat(ip, 27920, heartbeat({ name: ip, players }), clock.t)!;
    reg.probeReply(ip, r.probe!.token, clock.t);
  };
  return { app, reg, clock, list, add };
}

test('GET /servers: JSON, CORS, fullest first, made once a second', async () => {
  const { list, add, clock } = await setup();
  let res = await list();
  assert.equal(res.statusCode, 200);
  assert.equal(res.headers['access-control-allow-origin'], '*');
  assert.match(String(res.headers['content-type']), /^application\/json/);
  assert.equal(res.body, '[]');
  add('203.0.113.5', 1);
  add('203.0.113.6', 4);
  clock.t += 500;
  assert.equal((await list()).body, '[]', 'made again within the second');
  clock.t += 500;
  res = await list();
  assert.deepEqual(res.json().map((e: { address: string }) => e.address), ['203.0.113.6:27920', '203.0.113.5:27920']);
});

test('nothing but GET /servers', async () => {
  const { app } = await setup();
  for (const [method, url] of [['GET', '/code/K7Q2MX'], ['GET', '/'], ['POST', '/servers'], ['GET', '/servers/x']] as const) {
    assert.equal((await app.inject({ method, url })).statusCode, 404, `${method} ${url}`);
  }
});

test('rate limit per IP, an IPv6 /64 as one, X-Forwarded-For from the trusted proxy only', async () => {
  const { list } = await setup(3);
  const codes = async (h: Record<string, string>, from = '127.0.0.1') => {
    const out = [];
    for (let i = 0; i < 4; i++) out.push((await list(h, from)).statusCode);
    return out;
  };
  assert.deepEqual(await codes({ 'x-forwarded-for': '198.51.100.1' }), [200, 200, 200, 429]);
  assert.deepEqual(await codes({ 'x-forwarded-for': '198.51.100.2' }), [200, 200, 200, 429], 'another client behind the proxy');
  assert.equal((await list({ 'x-forwarded-for': '2001:db8::1' })).statusCode, 200);
  assert.deepEqual(await codes({ 'x-forwarded-for': '2001:db8::2' }), [200, 200, 429, 429], 'the same /64');
  assert.deepEqual(await codes({ 'x-forwarded-for': '198.51.100.3' }, '192.0.2.9'), [200, 200, 200, 429]);
  assert.equal((await list({ 'x-forwarded-for': '198.51.100.4' }, '192.0.2.9')).statusCode, 429, 'header from an untrusted address ignored');
});
