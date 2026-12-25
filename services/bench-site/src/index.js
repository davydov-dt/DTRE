// bench.openrts.dev: openRTS benchmark results (README.md).
//
//   POST   /api/results[?nick=...]   a result as the game sends it (openrts-bench-upload/1), gzip or not
//                                    -> 201 {id, url, delete_token}
//   DELETE /api/results/<id>         Authorization: Bearer <delete_token> -> {deleted, id}
//   GET    /api/results              the latest results as JSON (?gpu=&version=&page=)
//   GET    /r/<id>                   the result's page (?lang=en: English)
//   GET    /r/<id>.json              the JSON as it was uploaded
//   GET    /                         the latest results, filtered by card and version
//
// The client's address is read only to make the rate limit's key (a hash
// of it with the day); it is never stored, logged or passed on.

import { checkFormat, checkResult, cleanNick, Invalid, LIMITS } from './validate.js';
import { buildPage } from './pagedata.js';
import { pickLang, translator } from './i18n.js';
import { listPage, notFoundPage, resultPage } from './render.js';
import { postToDiscord, deleteFromDiscord } from './discord.js';
import {
    apiError, base64url, gunzipLimited, gzip, ID_PATTERN, isGzip, jsonResponse, newResultId, newToken, readLimited, sameText, sha256Hex,
} from './util.js';

const PAGE_SIZE = 25;
const CHUNK_BYTES = 1000000; // a raw piece's most bytes (D1: 2 MB a row)

export default {
    async fetch(request, env, ctx) {
        try {
            return await route(request, env, ctx);
        } catch (error) {
            // The kind of failure only: nothing of the request.
            console.error(`openrts-bench: ${error?.name || 'error'}: ${String(error?.message || '').slice(0, 200)}`);
            return apiError(500, 'server_error', 'Something went wrong on the site; try again later.');
        }
    },
};

async function route(request, env, ctx) {
    const url = new URL(request.url);
    const path = url.pathname;
    const method = request.method;

    if (path === '/api/results') {
        if (method === 'POST') return upload(request, env, ctx, url);
        if (method === 'GET' || method === 'HEAD') return listJson(env, url);
        return apiError(405, 'method_not_allowed', 'POST a result, or GET the list.', {}, { allow: 'GET, POST' });
    }
    const apiId = /^\/api\/results\/([^/]+)$/.exec(path);
    if (apiId) {
        if (method === 'DELETE') return remove(request, env, ctx, apiId[1]);
        return apiError(405, 'method_not_allowed', 'Only DELETE (with the delete token) here.', {}, { allow: 'DELETE' });
    }
    if (method !== 'GET' && method !== 'HEAD') return apiError(405, 'method_not_allowed', 'Only GET here.', {}, { allow: 'GET' });

    if (path === '/') return list(env, url);
    const raw = /^\/r\/([^/]+)\.json$/.exec(path);
    if (raw) return rawJson(env, raw[1]);
    const page = /^\/r\/([^/]+)$/.exec(path);
    if (page) return result(env, url, page[1]);
    if (path === '/robots.txt') return new Response('User-agent: *\nAllow: /\nDisallow: /api/\n', { headers: { 'content-type': 'text/plain; charset=utf-8' } });
    if (path === '/favicon.ico') return new Response(null, { status: 204 });
    return htmlPage((n) => notFoundPage({ tr: translator(pickLang(url)), path, query: url.search, nonce: n }), 404);
}

// ---------------------------------------------------------------------------
// Rate limits: the key is a hash of the client's address with the day and
// what is limited; the address itself goes nowhere.

async function allowed(limiter, request, what) {
    if (!limiter) return true;
    const address = request.headers.get('cf-connecting-ip') || 'unknown';
    const day = new Date().toISOString().slice(0, 10);
    const key = await sha256Hex(`openrts-bench|${what}|${day}|${address}`);
    const { success } = await limiter.limit({ key });
    return success;
}

const tooLarge = () =>
    apiError(413, 'too_large', `The result is larger than the site takes (${LIMITS.jsonBytes / 1024} KB unpacked, ${LIMITS.bodyBytes / 1024} KB sent).`, {
        limit_bytes: LIMITS.jsonBytes,
    });

// ---------------------------------------------------------------------------
// POST /api/results

async function upload(request, env, ctx, url) {
    const type = (request.headers.get('content-type') || '').split(';')[0].trim().toLowerCase();
    if (type !== 'application/json' && type !== 'application/gzip')
        return apiError(415, 'unsupported_media_type', 'Send the result as application/json (gzip-packed or not).');
    const length = Number(request.headers.get('content-length') || '0');
    if (length > LIMITS.bodyBytes) return tooLarge();
    if (!(await allowed(env.UPLOAD_LIMIT, request, 'upload')))
        return apiError(429, 'rate_limited', 'Too many uploads from here: wait a minute and try again.', { retry_after: 60 }, { 'retry-after': '60' });

    const body = await readLimited(request.body, LIMITS.bodyBytes);
    if (body === null) return tooLarge();
    if (body.byteLength === 0) return apiError(400, 'bad_json', 'The body is empty.');
    let json = body;
    let packed = null;
    if (isGzip(body)) {
        try {
            json = await gunzipLimited(body, LIMITS.jsonBytes);
        } catch {
            return apiError(400, 'bad_gzip', 'The body looks gzip-packed but does not unpack.');
        }
        if (json === null) return tooLarge();
        packed = body;
    } else if (body.byteLength > LIMITS.jsonBytes) {
        return tooLarge();
    }
    let doc;
    try {
        doc = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(json));
    } catch {
        return apiError(400, 'bad_json', 'The body is not JSON (UTF-8).');
    }
    let check;
    try {
        checkFormat(doc);
    } catch (error) {
        if (error instanceof Invalid)
            return apiError(422, 'unsupported_format', `${error.message} (openRTS 0.75.1 and later send it).`, { field: error.field });
        throw error;
    }
    try {
        check = checkResult(doc);
    } catch (error) {
        if (error instanceof Invalid) return apiError(422, 'invalid', error.message, { field: error.field });
        throw error;
    }

    // A brake on a flood from many addresses: so many uploads an hour in all.
    const now = Math.floor(Date.now() / 1000);
    const perHour = Number(env.UPLOADS_PER_HOUR || 120);
    const recent = await env.DB.prepare('SELECT COUNT(*) AS n FROM results WHERE created_at >= ?').bind(now - 3600).first('n');
    if (recent >= perHour) return apiError(429, 'busy', 'The site takes no more results this hour; try again later.', { retry_after: 600 }, { 'retry-after': '600' });

    // Kept as it came (gzip), or packed here; written anew where a path was taken out.
    let rawBytes = json.byteLength;
    let stored = packed;
    if (check.changed) {
        const cleaned = new TextEncoder().encode(JSON.stringify(doc));
        rawBytes = cleaned.byteLength;
        stored = await gzip(cleaned);
    } else if (!stored) {
        stored = await gzip(json);
    }

    const nick = cleanNick(url.searchParams.get('nick') || '');
    const page = buildPage(doc);
    const pageText = JSON.stringify(page);
    const token = newToken();
    const tokenHash = await sha256Hex(token);
    const segments = doc.segments;
    const first = segments[0];
    const fpsLow = Math.min(...segments.map((s) => s.summary.fps));
    const fpsHigh = Math.max(...segments.map((s) => s.summary.fps));
    const low1 = Math.min(...segments.map((s) => s.summary.low1));
    const c = doc.computer;

    for (let attempt = 0; attempt < 6; ++attempt) {
        const id = newResultId();
        const statements = [
            env.DB.prepare(
                `INSERT INTO results (id, created_at, kind, scene, version, run_date, measure_s, nick, cpu, processors, ram_mb, os, gpu, api, driver, vram_mb,
                 width, height, renderer, preset, aa, fps, fps_high, low1, segments, frames_total, raw_bytes, page, delete_hash)
                 VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
            ).bind(id, now, doc.kind, doc.scene, doc.version, doc.date, doc.measure_s, nick || null, c.cpu, c.processors, c.ram_mb, c.os, c.gpu, c.api,
                c.driver, c.vram_mb, first.settings.width, first.settings.height, first.settings.renderer, first.settings.preset, first.settings.aa,
                fpsLow, fpsHigh, low1, segments.length, check.frames, rawBytes, pageText, tokenHash),
            ...segments.map((s, i) =>
                env.DB.prepare(
                    `INSERT INTO segments (result_id, idx, segment, renderer, preset, aa, hdr, width, height, frames, fps, low1, low01, p50_ms, p95_ms,
                     p99_ms, worst_ms, cpu_ms, gpu_ms, vram_peak_mb) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
                ).bind(id, i, s.segment, s.settings.renderer, s.settings.preset, s.settings.aa, s.settings.hdr ? 1 : 0, s.settings.width, s.settings.height,
                    s.summary.frames, s.summary.fps, s.summary.low1, s.summary.low01, s.summary.p50_ms, s.summary.p95_ms, s.summary.p99_ms,
                    s.summary.worst_ms, s.summary.cpu_ms, s.summary.gpu_ms, s.summary.vram_peak_mb)),
        ];
        for (let part = 0, at = 0; at < stored.byteLength; ++part, at += CHUNK_BYTES)
            statements.push(env.DB.prepare('INSERT INTO raw_chunks (result_id, part, data) VALUES (?, ?, ?)').bind(id, part, stored.slice(at, at + CHUNK_BYTES).buffer));
        try {
            await env.DB.batch(statements);
        } catch (error) {
            // The same id drawn twice (one in 33 million a day): another.
            if (/UNIQUE|constraint/i.test(String(error?.message))) continue;
            throw error;
        }
        const link = `${url.origin}/r/${id}`;
        ctx.waitUntil(postToDiscord(env, id, page, nick, link));
        return jsonResponse(201, { id, url: link, delete_token: token, ...(check.stripped.length ? { stripped: check.stripped } : {}) });
    }
    return apiError(500, 'server_error', 'No free id was found; try again.');
}

// ---------------------------------------------------------------------------
// DELETE /api/results/<id>

async function remove(request, env, ctx, id) {
    if (!ID_PATTERN.test(id)) return apiError(404, 'not_found', 'No such result.');
    if (!(await allowed(env.DELETE_LIMIT, request, 'delete')))
        return apiError(429, 'rate_limited', 'Too many deletes from here: wait a minute and try again.', { retry_after: 60 }, { 'retry-after': '60' });
    const auth = /^Bearer\s+([A-Za-z0-9_-]{20,128})$/.exec(request.headers.get('authorization') || '');
    if (!auth) return apiError(401, 'no_token', 'Give the delete token: Authorization: Bearer <delete_token>.');
    const row = await env.DB.prepare('SELECT delete_hash, discord_message_id FROM results WHERE id = ?').bind(id).first();
    if (!row) return apiError(404, 'not_found', 'No such result (deleted already?).');
    if (!sameText(await sha256Hex(auth[1]), row.delete_hash)) return apiError(403, 'bad_token', 'The delete token is not this result\'s.');
    await env.DB.batch([
        env.DB.prepare('DELETE FROM raw_chunks WHERE result_id = ?').bind(id),
        env.DB.prepare('DELETE FROM segments WHERE result_id = ?').bind(id),
        env.DB.prepare('DELETE FROM results WHERE id = ?').bind(id),
    ]);
    if (row.discord_message_id) ctx.waitUntil(deleteFromDiscord(env, row.discord_message_id));
    return jsonResponse(200, { deleted: true, id });
}

// ---------------------------------------------------------------------------
// Reading

function nonce() {
    return base64url(crypto.getRandomValues(new Uint8Array(16)));
}

function html(text, status, nonceValue, maxAge) {
    const script = `'nonce-${nonceValue}'`;
    const style = `'nonce-${nonceValue}'`;
    return new Response(text, {
        status,
        headers: {
            'content-type': 'text/html; charset=utf-8',
            'cache-control': status === 200 ? `public, max-age=${maxAge}` : 'no-store',
            'content-security-policy': `default-src 'none'; script-src ${script}; style-src ${style}; img-src data:; base-uri 'none'; form-action 'self'; frame-ancestors 'none'`,
            'referrer-policy': 'no-referrer',
            'x-content-type-options': 'nosniff',
        },
    });
}

function htmlPage(render, status = 200, maxAge = 60) {
    const value = nonce();
    return html(render(value), status, value, maxAge);
}

async function result(env, url, id) {
    const tr = translator(pickLang(url));
    const row = ID_PATTERN.test(id) ? await env.DB.prepare('SELECT id, created_at, nick, page FROM results WHERE id = ?').bind(id).first() : null;
    if (!row) return htmlPage((n) => notFoundPage({ tr, path: url.pathname, query: url.search, nonce: n }), 404);
    const page = JSON.parse(row.page);
    return htmlPage((n) => resultPage({ tr, page, row, origin: url.origin, path: url.pathname, query: url.search, nonce: n }), 200, 300);
}

async function rawJson(env, id) {
    if (!ID_PATTERN.test(id)) return apiError(404, 'not_found', 'No such result.');
    const { results } = await env.DB.prepare('SELECT data FROM raw_chunks WHERE result_id = ? ORDER BY part').bind(id).all();
    if (!results.length) return apiError(404, 'not_found', 'No such result.');
    const parts = results.map((r) => new Uint8Array(r.data));
    const stream = new Blob(parts).stream().pipeThrough(new DecompressionStream('gzip'));
    return new Response(stream, {
        headers: {
            'content-type': 'application/json; charset=utf-8',
            'content-disposition': `inline; filename="bench-${id}.json"`,
            'cache-control': 'public, max-age=300',
            'x-content-type-options': 'nosniff',
        },
    });
}

function filtersOf(url) {
    const gpu = (url.searchParams.get('gpu') || '').slice(0, 128);
    const version = (url.searchParams.get('version') || '').slice(0, 48);
    const page = Math.min(Math.max(parseInt(url.searchParams.get('page') || '1', 10) || 1, 1), 1000);
    return { gpu, version, page };
}

async function latest(env, filters) {
    const where = [];
    const args = [];
    if (filters.gpu) {
        where.push('gpu = ?');
        args.push(filters.gpu);
    }
    if (filters.version) {
        where.push('version = ?');
        args.push(filters.version);
    }
    const sql = `SELECT id, created_at, kind, nick, gpu, cpu, width, height, renderer, preset, aa, fps, fps_high, low1, version, segments
        FROM results ${where.length ? 'WHERE ' + where.join(' AND ') : ''} ORDER BY created_at DESC, id DESC LIMIT ? OFFSET ?`;
    const { results } = await env.DB.prepare(sql).bind(...args, PAGE_SIZE + 1, (filters.page - 1) * PAGE_SIZE).all();
    return { rows: results.slice(0, PAGE_SIZE), hasMore: results.length > PAGE_SIZE };
}

async function list(env, url) {
    const tr = translator(pickLang(url));
    const filters = filtersOf(url);
    const [{ rows, hasMore }, gpus, versions] = await Promise.all([
        latest(env, filters),
        env.DB.prepare('SELECT gpu AS value, COUNT(*) AS n FROM results GROUP BY gpu ORDER BY n DESC, gpu LIMIT 200').all(),
        env.DB.prepare('SELECT version AS value, COUNT(*) AS n FROM results GROUP BY version ORDER BY MAX(created_at) DESC LIMIT 50').all(),
    ]);
    const options = { gpus: gpus.results, versions: versions.results };
    return htmlPage((n) =>
        listPage({ tr, rows, page: filters.page, filters: { gpu: filters.gpu, version: filters.version }, options, hasMore, path: url.pathname, query: url.search, nonce: n, origin: url.origin }), 200, 30);
}

async function listJson(env, url) {
    const filters = filtersOf(url);
    const { rows, hasMore } = await latest(env, filters);
    return jsonResponse(200, {
        page: filters.page,
        more: hasMore,
        results: rows.map((r) => ({ ...r, url: `${url.origin}/r/${r.id}` })),
    }, { 'cache-control': 'public, max-age=30' });
}
