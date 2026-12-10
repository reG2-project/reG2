import assert from 'node:assert/strict';
import { createSocket, type RemoteInfo } from 'node:dgram';
import { once } from 'node:events';
import { test } from 'node:test';
import { parseConfig } from '../src/config.ts';
import { startCoordinator } from '../src/coordinator.ts';
import { encodeToken, MSG_ACK, MSG_COOKIE, MSG_GOODBYE, MSG_PROBE, MSG_PROBE_REPLY, packetType } from '../src/wire.ts';
import { encodeHeartbeat, heartbeat, parseAck, parseCookie } from './helpers.ts';

const sleep = (milliseconds: number) => new Promise((resolve) => setTimeout(resolve, milliseconds));

// Polls check until it returns something, or fails after timeoutMs.
async function until<T>(what: string, check: () => Promise<T | undefined> | T | undefined, timeoutMs = 5000, every = 50): Promise<T> {
  for (const end = Date.now() + timeoutMs; Date.now() < end; await sleep(every)) {
    const value = await check();
    if (value !== undefined) return value;
  }
  throw new Error(`timed out waiting for ${what}`);
}

// A scripted game server: heartbeat, cookie, heartbeat, ack with the first probe, probe reply, listed, goodbye, gone.
test('integration: a server lists, is probed, says goodbye', async () => {
  const config = parseConfig(['--udp', '127.0.0.1:0', '--probe', '127.0.0.1:0', '--http', '127.0.0.1:0', '--heartbeat', '1s', '--ttl', '3s', '--probe-interval', '1s'], { silent: true });
  const coordinator = await startCoordinator(config);
  const game = createSocket('udp4');
  try {
    game.bind(0, '127.0.0.1');
    await once(game, 'listening');
    const inbox: { packet: Buffer; remote: RemoteInfo }[] = [];
    game.on('message', (packet, remote) => inbox.push({ packet, remote }));
    const next = (type: number) =>
      until(`message ${type}`, () => {
        const index = inbox.findIndex((message) => packetType(message.packet) === type);
        return index < 0 ? undefined : inbox.splice(index, 1)[0];
      });
    const send = (packet: Buffer) => game.send(packet, coordinator.udpPort, '127.0.0.1');
    const servers = async () => (await (await fetch(`${coordinator.httpUrl}/servers`)).json()) as { name: string; address: string; password: boolean }[];

    const baseHeartbeat = heartbeat({ nonce: 42, players: 1, flags: 1, name: 'Test game', map: 'downtown-6p', build: 'v0.9.0-abc1234' });
    send(encodeHeartbeat(baseHeartbeat));
    const cookie = parseCookie((await next(MSG_COOKIE)).packet)!;
    assert.equal(cookie.nonce, 42);
    assert.equal(inbox.length, 0, 'nothing but the cookie before it comes back');
    assert.deepEqual(await servers(), []);

    send(encodeHeartbeat({ ...baseHeartbeat, cookie: cookie.cookie }));
    const ack = parseAck((await next(MSG_ACK)).packet)!;
    assert.deepEqual([ack.nonce, ack.reachable, ack.listed, ack.interval, ack.ip, ack.port], [42, false, false, 1, '127.0.0.1', game.address().port]);
    const probe = await next(MSG_PROBE);
    assert.equal(probe.remote.port, coordinator.probePort, 'probe from the probe socket');
    const reply = Buffer.from(probe.packet);
    reply[4] = MSG_PROBE_REPLY;
    game.send(reply, probe.remote.port, probe.remote.address);

    const listed = await until('the listing', async () => (await servers()).find((server) => server.name === 'Test game'), 5000, 250);
    assert.deepEqual([listed.address, listed.password], [`127.0.0.1:${game.address().port}`, true]);
    send(encodeHeartbeat({ ...baseHeartbeat, cookie: cookie.cookie }));
    assert.ok(parseAck((await next(MSG_ACK)).packet)!.listed);

    send(encodeToken(MSG_GOODBYE, ack.token));
    await until('the listing to go', async () => ((await servers()).length === 0 ? true : undefined), 5000, 250);
    assert.equal(coordinator.udp.reg.size, 0);
  } finally {
    game.close();
    await coordinator.close();
  }
});
