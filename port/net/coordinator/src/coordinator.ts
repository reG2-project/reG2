import { createSocket, type Socket } from 'node:dgram';
import { once } from 'node:events';
import type { AddressInfo } from 'node:net';
import type { Logger } from 'pino';
import type { Config } from './config.ts';
import { buildHttp } from './http.ts';
import { Registry } from './registry.ts';
import { UdpServer } from './udp.ts';

// A running coordinator, with the ports it got (the tests ask for port 0).
export interface Coordinator {
  udp: UdpServer;
  udpPort: number;
  probePort: number;
  httpUrl: string;
  close(): Promise<void>;
}

async function bindUdp(host: string, port: number): Promise<Socket> {
  const socket = createSocket('udp4');
  socket.bind(port, host || undefined);
  await once(socket, 'listening');
  return socket;
}

// Opens the heartbeat and probe sockets and the HTTP server, and starts the one second tick.
export async function startCoordinator(cfg: Config, log?: Logger): Promise<Coordinator> {
  const heartbeatSocket = await bindUdp(cfg.udp.host, cfg.udp.port);
  const probeSocket = await bindUdp(cfg.probe.host, cfg.probe.port);
  const reg = new Registry(cfg, log);
  // Send errors also reach the 'error' handlers below.
  const ignoreSendError = () => {};
  const udp = new UdpServer({
    reg,
    intervalS: cfg.heartbeatS,
    send: (packet, ip, port) => heartbeatSocket.send(packet, port, ip, ignoreSendError),
    sendProbe: (packet, ip, port) => probeSocket.send(packet, port, ip, ignoreSendError),
  });
  // A UDP socket's errors (an ICMP unreachable seen on a send, say) concern one packet only.
  heartbeatSocket.on('error', (error) => log?.warn(error, 'udp'));
  probeSocket.on('error', (error) => log?.warn(error, 'probe'));
  heartbeatSocket.on('message', (packet, remote) => udp.handle(packet, remote.address, remote.port));
  probeSocket.on('message', (packet, remote) => udp.handleProbeReply(packet, remote.address));

  let http: Awaited<ReturnType<typeof buildHttp>>;
  try {
    http = await buildHttp({ reg });
    await http.listen({ host: cfg.http.host || '::', port: cfg.http.port });
  } catch (error) {
    heartbeatSocket.close();
    probeSocket.close();
    throw error;
  }
  const timer = setInterval(() => udp.tick(), 1000);
  const httpAddress = http.server.address() as AddressInfo;
  const httpHost = httpAddress.family === 'IPv6' ? `[${httpAddress.address}]` : httpAddress.address;
  return {
    udp,
    udpPort: heartbeatSocket.address().port,
    probePort: probeSocket.address().port,
    httpUrl: `http://${httpHost}:${httpAddress.port}`,
    async close() {
      clearInterval(timer);
      heartbeatSocket.close();
      probeSocket.close();
      await http.close();
    },
  };
}
