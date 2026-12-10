import cors from '@fastify/cors';
import Fastify from 'fastify';
import type { Registry } from './registry.ts';

export interface HttpOptions {
  reg: Registry;
  now?: () => number;
}

// GET /servers only, on loopback behind nginx, which does TLS and the per-IP limits (README.md).
export async function buildHttp(options: HttpOptions) {
  const now = options.now ?? Date.now;
  const app = Fastify({
    connectionTimeout: 10_000,
    requestTimeout: 10_000,
    keepAliveTimeout: 15_000,
  });
  // Any origin, so a web page can show the list.
  await app.register(cors, { origin: '*' });

  // The JSON is encoded once a second at most, however many ask for it.
  let cachedBody = '';
  let cachedAt = -Infinity;
  app.get('/servers', async (_request, reply) => {
    const time = now();
    // time < cachedAt: the clock went back, which would otherwise keep the old list that much longer.
    if (time - cachedAt >= 1000 || time < cachedAt) {
      cachedBody = JSON.stringify(options.reg.list(time));
      cachedAt = time;
    }
    return reply.type('application/json').send(cachedBody);
  });
  return app;
}
