// Small helpers: ids, tokens, hashes, bodies read with a cap, gzip.

// Crockford's base32 in lower case: no i, l, o, u (nothing to misread).
const ID_ALPHABET = '0123456789abcdefghjkmnpqrstvwxyz';
export const ID_PATTERN = /^\d{4}-\d{2}-\d{2}-[0-9a-hjkmnp-tv-z]{5}$/;

// "2026-12-20-k7x2q": the UTC date and 5 random characters.
export function newResultId(now = new Date()) {
    const bytes = crypto.getRandomValues(new Uint8Array(5));
    let tail = '';
    for (const b of bytes) tail += ID_ALPHABET[b & 31];
    return `${now.toISOString().slice(0, 10)}-${tail}`;
}

export function base64url(bytes) {
    let text = '';
    for (const b of bytes) text += String.fromCharCode(b);
    return btoa(text).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

// The delete token: 32 random bytes (only its hash is kept).
export function newToken() {
    return base64url(crypto.getRandomValues(new Uint8Array(32)));
}

export async function sha256Hex(text) {
    const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(text));
    return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, '0')).join('');
}

// Two hashes compared in a time that does not depend on where they differ.
export function sameText(a, b) {
    if (typeof a !== 'string' || typeof b !== 'string' || a.length !== b.length) return false;
    let diff = 0;
    for (let i = 0; i < a.length; ++i) diff |= a.charCodeAt(i) ^ b.charCodeAt(i);
    return diff === 0;
}

// A stream read whole, at most `limit` bytes: null when it is longer (the
// rest not read).
export async function readLimited(stream, limit) {
    if (!stream) return new Uint8Array(0);
    const reader = stream.getReader();
    const parts = [];
    let total = 0;
    for (;;) {
        const { done, value } = await reader.read();
        if (done) break;
        total += value.byteLength;
        if (total > limit) {
            await reader.cancel().catch(() => {});
            return null;
        }
        parts.push(value);
    }
    const out = new Uint8Array(total);
    let at = 0;
    for (const part of parts) {
        out.set(part, at);
        at += part.byteLength;
    }
    return out;
}

export function isGzip(bytes) {
    return bytes.byteLength >= 2 && bytes[0] === 0x1f && bytes[1] === 0x8b;
}

// gzip unpacked, at most `limit` bytes: null when it unpacks to more
// (a "zip bomb" stops there); throws when it is not gzip.
export async function gunzipLimited(bytes, limit) {
    const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream('gzip'));
    return readLimited(stream, limit);
}

export async function gzip(bytes) {
    const stream = new Blob([bytes]).stream().pipeThrough(new CompressionStream('gzip'));
    return new Uint8Array(await new Response(stream).arrayBuffer());
}

export function jsonResponse(status, body, headers = {}) {
    return new Response(JSON.stringify(body), {
        status,
        headers: {
            'content-type': 'application/json; charset=utf-8',
            'cache-control': 'no-store',
            'x-content-type-options': 'nosniff',
            ...headers,
        },
    });
}

export function apiError(status, error, message, extra = {}, headers = {}) {
    return jsonResponse(status, { error, message, ...extra }, headers);
}
