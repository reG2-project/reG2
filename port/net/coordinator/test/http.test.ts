import assert from 'node:assert/strict';
import { test } from 'node:test';
import { buildHttp } from '../src/http.ts';
import { Registry } from '../src/registry.ts';
import { heartbeat, testCfg } from './helpers.ts';

async function setup() {
  const clock = { t: 1_000_000 };
  const reg = new Registry({ ...testCfg, maxListings: 10 });
  const app = await buildHttp({ reg, now: () => clock.t });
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
