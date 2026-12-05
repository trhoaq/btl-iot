const encoder = new TextEncoder();
const decoder = new TextDecoder();
const MAX_PAYLOAD_BYTES = 1024;
const READ_LIMIT = 120;
const RETENTION_MS = 24 * 60 * 60 * 1000;

function json(data, status = 200) {
  return Response.json(data, {
    status,
    headers: { 'Cache-Control': 'no-store' },
  });
}

async function matches(actual, expected) {
  if (!actual || !expected || actual.length > 4096) return false;
  const [input, target] = await Promise.all(
    [actual, expected].map((value) => crypto.subtle.digest('SHA-256', encoder.encode(value))),
  );
  const inputBytes = new Uint8Array(input);
  const targetBytes = new Uint8Array(target);
  let difference = 0;
  for (let i = 0; i < inputBytes.length; i++) difference |= inputBytes[i] ^ targetBytes[i];
  return difference === 0;
}

async function readBatch(request) {
  if (!request.body) return null;
  const reader = request.body.getReader();
  const bytes = new Uint8Array(MAX_PAYLOAD_BYTES);
  let length = 0;
  try {
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      if (length + value.length > bytes.length) {
        await reader.cancel();
        return null;
      }
      bytes.set(value, length);
      length += value.length;
    }
    const { id, data } = JSON.parse(decoder.decode(bytes.subarray(0, length)));
    if (typeof id !== 'string' || !/^[0-9a-f]{16}-[0-9a-f]{8}$/.test(id) ||
        typeof data !== 'string' || !data || data.length > 960) return null;
    const rawBytes = Uint8Array.from(atob(data), (char) => char.charCodeAt(0));
    if (!rawBytes.length || rawBytes.length > 720) return null;
    return { id, uart: decoder.decode(rawBytes) };
  } catch {
    return null;
  }
}

async function ingest(request, env) {
  if (request.method !== 'POST') return json({ error: 'method_not_allowed' }, 405);
  if (!env.INGEST_TOKEN || !await matches(request.headers.get('Authorization'), `Bearer ${env.INGEST_TOKEN}`)) {
    return json({ error: 'unauthorized' }, 401);
  }
  const batch = await readBatch(request);
  if (!batch) return json({ error: 'invalid_batch' }, 400);

  await env.DB.prepare(
    'INSERT INTO readings (batch_id, received_at, uart) VALUES (?, ?, ?) ON CONFLICT(batch_id) DO NOTHING',
  ).bind(batch.id, Date.now(), batch.uart).run();
  return new Response(null, { status: 204 });
}

async function readings(url, env) {
  const cursor = url.searchParams.get('after');
  if (cursor !== null && (!/^\d+$/.test(cursor) || !Number.isSafeInteger(Number(cursor)))) {
    return json({ error: 'invalid_cursor' }, 400);
  }

  const cutoff = Date.now() - RETENTION_MS;
  const nodeId = url.searchParams.get('node_id');
  let query;
  if (nodeId !== null) {
    const select = 'SELECT s.reading_id AS id, r.received_at AS receivedAt, s.uart FROM station_readings s JOIN readings r ON r.row_id = s.reading_id WHERE s.node_id = ? AND r.received_at >= ?';
    query = cursor === null
      ? env.DB.prepare(select + ' ORDER BY s.reading_id DESC LIMIT ?').bind(nodeId, cutoff, READ_LIMIT)
      : env.DB.prepare(select + ' AND s.reading_id > ? ORDER BY s.reading_id LIMIT ?').bind(nodeId, cutoff, Number(cursor), READ_LIMIT);
  } else {
    query = cursor === null
    ? env.DB.prepare('SELECT row_id AS id, received_at AS receivedAt, uart FROM readings WHERE received_at >= ? ORDER BY row_id DESC LIMIT ?')
      .bind(cutoff, READ_LIMIT)
    : env.DB.prepare('SELECT row_id AS id, received_at AS receivedAt, uart FROM readings WHERE row_id > ? AND received_at >= ? ORDER BY row_id LIMIT ?')
      .bind(Number(cursor), cutoff, READ_LIMIT);
  }
  const { results } = await query.all();
  return json({ readings: cursor === null ? results.reverse() : results });
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (url.pathname === '/api/ingest' || url.pathname === '/api/ingest/') return ingest(request, env);

    if (!env.DASHBOARD_PASSWORD) return json({ error: 'dashboard_not_configured' }, 503);
    const dashboardUser = env.DASHBOARD_USER || 'weather';
    const login = encoder.encode(`${dashboardUser}:${env.DASHBOARD_PASSWORD}`);
    const basic = btoa(String.fromCharCode(...login));
    if (!await matches(request.headers.get('Authorization'), `Basic ${basic}`)) {
      return new Response('Vui lòng đăng nhập dashboard.', {
        status: 401,
        headers: {
          'WWW-Authenticate': 'Basic realm="ESP32 UART", charset="UTF-8"',
          'Cache-Control': 'no-store',
        },
      });
    }

    if (url.pathname === '/api/readings' && request.method === 'GET') return readings(url, env);
    if (url.pathname === '/api/stations' && request.method === 'GET') {
      const { results } = await env.DB.prepare(
        'SELECT node_id, name, latitude, longitude, note, last_received_at AS lastReceivedAt FROM stations ORDER BY node_id = ?, coalesce(name, node_id)',
      ).bind('').all();
      return json({ stations: results });
    }
    if (url.pathname.startsWith('/api/')) return json({ error: 'not_found' }, 404);
    if (request.method !== 'GET' && request.method !== 'HEAD') return json({ error: 'method_not_allowed' }, 405);

    const asset = await env.ASSETS.fetch(request);
    const response = new Response(asset.body, asset);
    response.headers.set('Cache-Control', 'private, no-store');
    response.headers.set('X-Content-Type-Options', 'nosniff');
    response.headers.set('Content-Security-Policy', "default-src 'self'; img-src 'self' https://tiles.track-asia.com data:; object-src 'none'; frame-ancestors 'none'");
    return response;
  },

  async scheduled(controller, env) {
    await env.DB.prepare('DELETE FROM readings WHERE received_at < ?')
      .bind(controller.scheduledTime - RETENTION_MS).run();
  },
};
