import cors from '@fastify/cors';
import Fastify from 'fastify';
import type { Registry } from './registry.ts';

export interface HttpOptions {
  reg: Registry;
  now?: () => number;
}

// GET /servers only, on loopback behind nginx, which does TLS and the per-IP limits (README.md).
export async function buildHttp(o: HttpOptions) {
  const now = o.now ?? Date.now;
  const app = Fastify({
    connectionTimeout: 10_000,
    requestTimeout: 10_000,
    keepAliveTimeout: 15_000,
  });
  await app.register(cors, { origin: '*' });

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
