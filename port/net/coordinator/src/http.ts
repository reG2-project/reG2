import Fastify from 'fastify';
import type { Registry } from './registry.ts';

// GET /servers only, on loopback behind nginx, which does TLS and the per-IP limits (README.md).
export async function buildHttp(reg: Registry) {
  const app = Fastify({
    connectionTimeout: 10_000,
    requestTimeout: 10_000,
    keepAliveTimeout: 15_000,
  });
  app.get('/servers', async (_request, reply) => {
    // Any origin, so a web page can read the list (a simple GET: no preflight to answer).
    return reply.header('access-control-allow-origin', '*').send(reg.list(Date.now()));
  });
  return app;
}
