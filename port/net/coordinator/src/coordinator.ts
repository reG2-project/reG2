import { createSocket, type Socket } from 'node:dgram';
import { once } from 'node:events';
import type { AddressInfo } from 'node:net';
import type { Logger } from 'pino';
import type { Config } from './config.ts';
import { DenyList } from './deny.ts';
import { buildHttp } from './http.ts';
import { Registry } from './registry.ts';
import { UdpServer } from './udp.ts';

export interface Coordinator {
  udp: UdpServer;
  udpPort: number;
  probePort: number;
  httpUrl: string;
  reloadDeny(): void;
  close(): Promise<void>;
}

async function bindUdp(host: string, port: number): Promise<Socket> {
  const s = createSocket('udp4');
  s.bind(port, host || undefined);
  await once(s, 'listening');
  return s;
}

export async function startCoordinator(cfg: Config, log?: Logger): Promise<Coordinator> {
  const main = await bindUdp(cfg.udp.host, cfg.udp.port);
  const probe = await bindUdp(cfg.probe.host, cfg.probe.port);
  const reg = new Registry(cfg, log);
  const ignore = () => {};
  const udp = new UdpServer({
    reg,
    intervalS: cfg.heartbeatS,
    send: (b, ip, port) => main.send(b, port, ip, ignore),
    sendProbe: (b, ip, port) => probe.send(b, port, ip, ignore),
  });
  // A UDP socket's errors (an ICMP unreachable seen on a send, say) concern one packet only.
  main.on('error', (e) => log?.warn(e, 'udp'));
  probe.on('error', (e) => log?.warn(e, 'probe'));
  main.on('message', (b, r) => udp.handle(b, r.address, r.port));
  probe.on('message', (b, r) => udp.handleProbeReply(b, r.address));

  const reloadDeny = () => {
    if (!cfg.deny) return;
    try {
      const d = DenyList.load(cfg.deny);
      reg.setDeny(d);
      log?.info(`deny: ${d.prefixes} prefixes, ${d.words.length} words`);
    } catch (e) {
      log?.error(e, 'deny: the last list kept');
    }
  };
  if (cfg.deny) reg.setDeny(DenyList.load(cfg.deny));

  let http: Awaited<ReturnType<typeof buildHttp>>;
  try {
    http = await buildHttp({ reg, trustProxy: cfg.trustProxy });
    await http.listen({ host: cfg.http.host || '::', port: cfg.http.port });
  } catch (e) {
    main.close();
    probe.close();
    throw e;
  }
  const timer = setInterval(() => udp.tick(), 1000);
  const addr = http.server.address() as AddressInfo;
  return {
    udp,
    udpPort: main.address().port,
    probePort: probe.address().port,
    httpUrl: `http://${addr.family === 'IPv6' ? `[${addr.address}]` : addr.address}:${addr.port}`,
    reloadDeny,
    async close() {
      clearInterval(timer);
      main.close();
      probe.close();
      await http.close();
    },
  };
}
