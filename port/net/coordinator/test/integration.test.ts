import assert from 'node:assert/strict';
import { createSocket, type RemoteInfo } from 'node:dgram';
import { once } from 'node:events';
import { test } from 'node:test';
import { parseConfig } from '../src/config.ts';
import { startCoordinator } from '../src/coordinator.ts';
import { encodeToken, MSG_ACK, MSG_COOKIE, MSG_GOODBYE, MSG_PROBE, MSG_PROBE_REPLY, packetType } from '../src/wire.ts';
import { encodeHeartbeat, heartbeat, parseAck, parseCookie } from './helpers.ts';

const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

async function until<T>(what: string, f: () => Promise<T | undefined> | T | undefined, ms = 5000, every = 50): Promise<T> {
  for (const end = Date.now() + ms; Date.now() < end; await sleep(every)) {
    const v = await f();
    if (v !== undefined) return v;
  }
  throw new Error(`timed out waiting for ${what}`);
}

// A scripted game server: heartbeat, cookie, heartbeat, ack with the first probe, probe reply, listed, goodbye, gone.
test('integration: a server lists, is probed, says goodbye', async () => {
  const cfg = parseConfig(['-udp', '127.0.0.1:27960', '-probe', '127.0.0.1:27961', '-http', '127.0.0.1:27962', '-heartbeat', '1s', '-ttl', '3s', '-probe-interval', '1s'])!;
  const c = await startCoordinator(cfg);
  const game = createSocket('udp4');
  try {
    game.bind(27963, '127.0.0.1');
    await once(game, 'listening');
    const inbox: { b: Buffer; r: RemoteInfo }[] = [];
    game.on('message', (b, r) => inbox.push({ b, r }));
    const next = (type: number) =>
      until(`message ${type}`, () => {
        const i = inbox.findIndex((m) => packetType(m.b) === type);
        return i < 0 ? undefined : inbox.splice(i, 1)[0];
      });
    const send = (b: Buffer) => game.send(b, 27960, '127.0.0.1');
    const servers = async () => (await (await fetch(`${c.httpUrl}/servers`)).json()) as { name: string; address: string; password: boolean }[];

    const hb = heartbeat({ nonce: 42, players: 1, flags: 1, name: 'Test game', map: 'downtown-6p', build: 'v0.9.0-abc1234' });
    send(encodeHeartbeat(hb));
    const cookie = parseCookie((await next(MSG_COOKIE)).b)!;
    assert.equal(cookie.nonce, 42);
    assert.equal(inbox.length, 0, 'nothing but the cookie before it comes back');
    assert.deepEqual(await servers(), []);

    send(encodeHeartbeat({ ...hb, cookie: cookie.cookie }));
    const ack = parseAck((await next(MSG_ACK)).b)!;
    assert.deepEqual([ack.nonce, ack.reachable, ack.listed, ack.interval, ack.ip, ack.port], [42, false, false, 1, '127.0.0.1', 27963]);
    const probe = await next(MSG_PROBE);
    assert.equal(probe.r.port, 27961, 'probe from the probe socket');
    const reply = Buffer.from(probe.b);
    reply[4] = MSG_PROBE_REPLY;
    game.send(reply, probe.r.port, probe.r.address);

    const listed = await until('the listing', async () => (await servers()).find((s) => s.name === 'Test game'), 5000, 250);
    assert.deepEqual([listed.address, listed.password], ['127.0.0.1:27963', true]);
    send(encodeHeartbeat({ ...hb, cookie: cookie.cookie }));
    assert.ok(parseAck((await next(MSG_ACK)).b)!.listed);

    send(encodeToken(MSG_GOODBYE, ack.token));
    await until('the listing to go', async () => ((await servers()).length === 0 ? true : undefined), 5000, 250);
    assert.equal(c.udp.reg.size, 0);
  } finally {
    game.close();
    await c.close();
  }
});

test('integration: a silent server expires', async () => {
  const cfg = parseConfig(['-udp', '127.0.0.1:27964', '-probe', '127.0.0.1:0', '-http', '127.0.0.1:27965', '-heartbeat', '1s', '-ttl', '2s'])!;
  const c = await startCoordinator(cfg);
  const game = createSocket('udp4');
  try {
    game.bind(0, '127.0.0.1');
    await once(game, 'listening');
    const [b] = await new Promise<[Buffer]>((resolve) => {
      game.once('message', (m) => resolve([m]));
      game.send(encodeHeartbeat(heartbeat()), 27964, '127.0.0.1');
    });
    game.send(encodeHeartbeat(heartbeat({ cookie: parseCookie(b)!.cookie })), 27964, '127.0.0.1');
    await until('the listing', () => (c.udp.reg.size === 1 ? true : undefined));
    await until('the expiry', () => (c.udp.reg.size === 0 ? true : undefined), 5000);
  } finally {
    game.close();
    await c.close();
  }
});
