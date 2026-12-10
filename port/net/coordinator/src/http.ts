import cors from '@fastify/cors';
import rateLimit from '@fastify/rate-limit';
import Fastify from 'fastify';
import { ipKey } from './limit.ts';
import type { Registry } from './registry.ts';

export interface HttpOptions {
  reg: Registry;
  trustProxy: string[]; // the proxies whose X-Forwarded-For is believed
  now?: () => number;
  rateMax?: number; // requests per IP (an IPv6 /64) per rateWindowMs
  rateWindowMs?: number;
}

// GET /servers only. TLS, connection caps and slow clients are left to Caddy in front (README.md).
export async function buildHttp(o: HttpOptions) {
  const now = o.now ?? Date.now;
  const app = Fastify({
    trustProxy: o.trustProxy,
    connectionTimeout: 10_000,
    requestTimeout: 10_000,
    keepAliveTimeout: 15_000,
  });
  await app.register(cors, { origin: '*' });
  await app.register(rateLimit, {
    max: o.rateMax ?? 20,
    timeWindow: o.rateWindowMs ?? 4000,
    cache: 65536,
    keyGenerator: (req) => ipKey(req.ip),
  });

  // Encoded once a second at most however many ask for it.
  let body = '';
  let madeAt = -Infinity;
  app.get('/servers', async (_req, reply) => {
    const t = now();
    if (t - madeAt >= 1000 || t < madeAt) {
      body = JSON.stringify(o.reg.list(t));
      madeAt = t;
    }
    return reply.type('application/json').send(body);
  });
  return app;
}
