import assert from 'node:assert/strict';
import { test } from 'node:test';
import { buildHttp } from '../src/http.ts';
import { Registry } from '../src/registry.ts';
import { heartbeat, testCfg } from './helpers.ts';

async function setup() {
  const registry = new Registry({ ...testCfg, maxListings: 10 });
  const app = await buildHttp(registry);
  const addReachable = (ip: string, players: number) => {
    const now = Date.now();
    const result = registry.heartbeat(ip, 27920, heartbeat({ name: ip, players }), now)!;
    registry.probeReply(ip, result.probe!.token, now);
  };
  return { app, addReachable };
}

test('GET /servers: JSON, CORS, fullest first', async () => {
  const { app, addReachable } = await setup();
  let response = await app.inject({ method: 'GET', url: '/servers' });
  assert.equal(response.statusCode, 200);
  assert.equal(response.headers['access-control-allow-origin'], '*');
  assert.match(String(response.headers['content-type']), /^application\/json/);
  assert.equal(response.body, '[]');
  addReachable('203.0.113.5', 1);
  addReachable('203.0.113.6', 4);
  response = await app.inject({ method: 'GET', url: '/servers' });
  assert.deepEqual(response.json().map((entry: { address: string }) => entry.address), ['203.0.113.6:27920', '203.0.113.5:27920']);
});

test('nothing but GET /servers', async () => {
  const { app } = await setup();
  for (const [method, url] of [['GET', '/'], ['POST', '/servers'], ['GET', '/servers/x']] as const) {
    assert.equal((await app.inject({ method, url })).statusCode, 404, `${method} ${url}`);
  }
});
