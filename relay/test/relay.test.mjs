import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import https from 'node:https';
import { fileURLToPath } from 'node:url';
import tls from 'node:tls';
import test from 'node:test';

import { RoomRegistry } from '../src/rooms.mjs';
import { accountFromSiteAnswer, createRelay } from '../src/server.mjs';

const fixtures = new URL('./fixtures/', import.meta.url);
const cert = readFileSync(fileURLToPath(new URL('localhost-cert.pem', fixtures)));
const key = readFileSync(fileURLToPath(new URL('localhost-key.pem', fixtures)));

const ACCOUNTS = { goodA: 'Alice', goodB: 'Bob', goodC: 'Carol' };

async function fakeValidator(token) {
    const username = ACCOUNTS[token];
    return username ? { username } : null;
}

async function makeRelay(options = {}) {
    const registry = options.registry ?? new RoomRegistry({ roomTtlMs: 45_000, ticketTtlMs: 60_000, maxPlayersLimit: 16, ...options.registryOptions });
    const relay = createRelay({
        tls: { cert, key },
        publicHost: '127.0.0.1',
        apiPort: 0,
        dataPort: 0,
        validator: options.validator ?? fakeValidator,
        registry,
        log: () => {},
        pairTimeoutMs: options.pairTimeoutMs ?? 400,
        authCacheTtlMs: 0,
        sweepIntervalMs: 50,
    });
    const ports = await relay.listen();
    return { relay, registry, ports };
}

function api(port, method, path, { token, body } = {}) {
    return new Promise((resolve, reject) => {
        const data = body === undefined ? null : Buffer.from(JSON.stringify(body));
        const headers = {};
        if (token) headers.Authorization = `Bearer ${token}`;
        if (data) {
            headers['Content-Type'] = 'application/json';
            headers['Content-Length'] = String(data.length);
        }
        const request = https.request(
            { host: '127.0.0.1', port, method, path, headers, rejectUnauthorized: false },
            (response) => {
                const chunks = [];
                response.on('data', (chunk) => chunks.push(chunk));
                response.on('end', () => {
                    const text = Buffer.concat(chunks).toString('utf8');
                    let json = null;
                    try {
                        json = JSON.parse(text);
                    } catch {
                        // keep null
                    }
                    resolve({ status: response.statusCode, body: json, text });
                });
            },
        );
        request.on('error', reject);
        if (data) request.write(data);
        request.end();
    });
}

function connectData(port) {
    return new Promise((resolve, reject) => {
        const socket = tls.connect({ host: '127.0.0.1', port, rejectUnauthorized: false });
        socket.once('secureConnect', () => resolve(socket));
        socket.once('error', reject);
    });
}

class Reader {
    constructor(socket) {
        this.socket = socket;
        this.buffer = Buffer.alloc(0);
        this.waiters = [];
        this.closed = false;
        this.closePromise = new Promise((resolve) => {
            socket.once('close', () => {
                this.closed = true;
                resolve();
                this.pump();
            });
        });
        socket.on('error', () => {});
        socket.on('data', (chunk) => {
            this.buffer = this.buffer.length === 0 ? chunk : Buffer.concat([this.buffer, chunk]);
            this.pump();
        });
    }

    pump() {
        while (this.waiters.length > 0) {
            const waiter = this.waiters[0];
            if (waiter.kind === 'line') {
                const newline = this.buffer.indexOf(0x0a);
                if (newline < 0) {
                    if (this.closed) {
                        this.waiters.shift();
                        waiter.reject(new Error('connection closed before line'));
                    }
                    break;
                }
                let line = this.buffer.subarray(0, newline).toString('utf8');
                if (line.endsWith('\r')) line = line.slice(0, -1);
                this.buffer = this.buffer.subarray(newline + 1);
                this.waiters.shift();
                waiter.resolve(line);
                continue;
            }
            if (waiter.kind === 'exact') {
                if (this.buffer.length >= waiter.size) {
                    const out = this.buffer.subarray(0, waiter.size);
                    this.buffer = this.buffer.subarray(waiter.size);
                    this.waiters.shift();
                    waiter.resolve(out);
                    continue;
                }
                if (this.closed) {
                    this.waiters.shift();
                    waiter.reject(new Error(`connection closed with ${this.buffer.length} of ${waiter.size} bytes`));
                }
                break;
            }
            break;
        }
    }

    wait(kind, size) {
        return new Promise((resolve, reject) => {
            const waiter = { kind, size, resolve, reject };
            const timer = setTimeout(() => {
                const index = this.waiters.indexOf(waiter);
                if (index >= 0) this.waiters.splice(index, 1);
                reject(new Error(`${kind} read timed out`));
            }, 5_000);
            const doneResolve = resolve;
            const doneReject = reject;
            waiter.resolve = (value) => {
                clearTimeout(timer);
                doneResolve(value);
            };
            waiter.reject = (error) => {
                clearTimeout(timer);
                doneReject(error);
            };
            this.waiters.push(waiter);
            this.pump();
        });
    }

    line() {
        return this.wait('line');
    }

    exact(size) {
        return this.wait('exact', size);
    }
}

test('api: authentication, private/public rooms, ownership and heartbeat', async () => {
    const { relay, ports } = await makeRelay();
    try {
        const health = await api(ports.apiPort, 'GET', '/api/health');
        assert.equal(health.status, 200);
        assert.equal(health.body.ok, true);

        const noAuth = await api(ports.apiPort, 'GET', '/api/mp/rooms');
        assert.equal(noAuth.status, 401);
        const badAuth = await api(ports.apiPort, 'GET', '/api/mp/rooms', { token: 'nobody' });
        assert.equal(badAuth.status, 401);
        const badBearer = await api(ports.apiPort, 'GET', '/api/mp/rooms', { token: 'bad token with spaces' });
        assert.equal(badBearer.status, 401);

        const privateRoom = await api(ports.apiPort, 'POST', '/api/mp/rooms', {
            token: 'goodA',
            body: { visibility: 'private', title: 'Friends', route: 'Kuban_RTS' },
        });
        assert.equal(privateRoom.status, 201);
        assert.match(privateRoom.body.roomId, /^[0-9A-HJKMNP-TV-Z]{8}$/);
        assert.equal(privateRoom.body.dataHost, '127.0.0.1');
        assert.equal(privateRoom.body.dataPort, ports.dataPort);
        assert.ok(privateRoom.body.hostSecret);

        const publicRoom = await api(ports.apiPort, 'POST', '/api/mp/rooms', {
            token: 'goodB',
            body: { visibility: 'public', title: 'Evening', route: 'Kuban_RTS', maxPlayers: 4 },
        });
        assert.equal(publicRoom.status, 201);

        const listed = await api(ports.apiPort, 'GET', '/api/mp/rooms', { token: 'goodC' });
        assert.equal(listed.status, 200);
        assert.equal(listed.body.rooms.length, 1);
        assert.equal(listed.body.rooms[0].roomId, publicRoom.body.roomId);
        assert.equal(listed.body.rooms[0].host, 'Bob');
        assert.ok(!JSON.stringify(listed.body).includes('hostSecret'));
        assert.ok(!JSON.stringify(listed.body).includes(privateRoom.body.roomId));

        const byOther = await api(ports.apiPort, 'POST', `/api/mp/rooms/${privateRoom.body.roomId}/heartbeat`, { token: 'goodB' });
        assert.equal(byOther.status, 403);
        const byHost = await api(ports.apiPort, 'POST', `/api/mp/rooms/${privateRoom.body.roomId}/heartbeat`, { token: 'goodA' });
        assert.equal(byHost.status, 200);
        assert.equal(byHost.body.maxPlayers, 16);

        const missing = await api(ports.apiPort, 'POST', '/api/mp/rooms/ZZZZZZZZ/join', { token: 'goodB' });
        assert.equal(missing.status, 404);
        assert.equal(missing.body.error.code, 'not_found');
        const badId = await api(ports.apiPort, 'POST', '/api/mp/rooms/not-a-room/join', { token: 'goodB' });
        assert.equal(badId.status, 404);

        const join = await api(ports.apiPort, 'POST', `/api/mp/rooms/${privateRoom.body.roomId.toLowerCase()}/join`, { token: 'goodB' });
        assert.equal(join.status, 200);
        assert.equal(join.body.roomId, privateRoom.body.roomId);
        assert.ok(join.body.ticket);
        assert.equal(join.body.dataPort, ports.dataPort);

        const closedByOther = await api(ports.apiPort, 'POST', `/api/mp/rooms/${publicRoom.body.roomId}/close`, { token: 'goodA' });
        assert.equal(closedByOther.status, 403);
        const closed = await api(ports.apiPort, 'POST', `/api/mp/rooms/${publicRoom.body.roomId}/close`, { token: 'goodB' });
        assert.equal(closed.status, 200);
        const joinClosed = await api(ports.apiPort, 'POST', `/api/mp/rooms/${publicRoom.body.roomId}/join`, { token: 'goodC' });
        assert.equal(joinClosed.status, 404);
    } finally {
        await relay.close();
    }
});

test('api: capacity counts connected players and outstanding tickets', async () => {
    const { relay, ports } = await makeRelay();
    try {
        const created = await api(ports.apiPort, 'POST', '/api/mp/rooms', {
            token: 'goodA',
            body: { visibility: 'private', title: 'Two seats', route: 'R', maxPlayers: 2 },
        });
        const id = created.body.roomId;
        const first = await api(ports.apiPort, 'POST', `/api/mp/rooms/${id}/join`, { token: 'goodB' });
        const second = await api(ports.apiPort, 'POST', `/api/mp/rooms/${id}/join`, { token: 'goodC' });
        assert.equal(first.status, 200);
        assert.equal(second.status, 200);
        const third = await api(ports.apiPort, 'POST', `/api/mp/rooms/${id}/join`, { token: 'goodB' });
        assert.equal(third.status, 409);
        assert.equal(third.body.error.code, 'full');
    } finally {
        await relay.close();
    }
});

test('data: host stream pairs with a ticket once, copies bytes both ways', async () => {
    const { relay, ports } = await makeRelay();
    const sockets = [];
    try {
        const created = await api(ports.apiPort, 'POST', '/api/mp/rooms', {
            token: 'goodA',
            body: { visibility: 'private', title: 'Tunnel', route: 'Kuban_RTS' },
        });
        const { roomId, hostSecret } = created.body;

        const host = await connectData(ports.dataPort);
        sockets.push(host);
        const hostReader = new Reader(host);
        host.write(`HOST ${roomId} ${hostSecret}\n`);

        const join = await api(ports.apiPort, 'POST', `/api/mp/rooms/${roomId}/join`, { token: 'goodB' });
        assert.equal(join.status, 200);
        const client = await connectData(ports.dataPort);
        sockets.push(client);
        const clientReader = new Reader(client);
        client.write(`JOIN ${roomId} ${join.body.ticket}\n`);

        assert.equal(await hostReader.line(), 'OK');
        assert.equal(await clientReader.line(), 'OK');

        // After OK the host side pretends to be the game server: it echoes
        // every byte back. The client sends a binary payload larger than one
        // TCP segment and gets the same bytes back.
        host.on('data', (chunk) => host.write(chunk));
        const payload = Buffer.alloc(256 * 1024);
        for (let i = 0; i < payload.length; ++i) payload[i] = i % 251;
        client.write(payload);
        const echoed = await clientReader.exact(payload.length);
        assert.ok(echoed.equals(payload));

        // The ticket is single-use.
        const reuse = await connectData(ports.dataPort);
        sockets.push(reuse);
        const reuseReader = new Reader(reuse);
        reuse.write(`JOIN ${roomId} ${join.body.ticket}\n`);
        assert.equal(await reuseReader.line(), 'ERR join');

        // Closing the room cuts both ends of the tunnel.
        const bothClosed = Promise.all([hostReader.closePromise, clientReader.closePromise]);
        const closed = await api(ports.apiPort, 'POST', `/api/mp/rooms/${roomId}/close`, { token: 'goodA' });
        assert.equal(closed.status, 200);
        await bothClosed;
    } finally {
        for (const socket of sockets) socket.destroy();
        await relay.close();
    }
});

test('data: bad handshakes, no host timeout and host gone', async () => {
    const { relay, ports } = await makeRelay({ pairTimeoutMs: 200 });
    const sockets = [];
    try {
        const created = await api(ports.apiPort, 'POST', '/api/mp/rooms', {
            token: 'goodA',
            body: { visibility: 'public', title: 'Wait', route: 'R', maxPlayers: 2 },
        });
        const { roomId, hostSecret } = created.body;

        const badSecret = await connectData(ports.dataPort);
        sockets.push(badSecret);
        const badSecretReader = new Reader(badSecret);
        badSecret.write(`HOST ${roomId} wrong\n`);
        assert.equal(await badSecretReader.line(), 'ERR auth');

        const badLine = await connectData(ports.dataPort);
        sockets.push(badLine);
        const badLineReader = new Reader(badLine);
        badLine.write('NOPE\n');
        assert.equal(await badLineReader.line(), 'ERR bad-handshake');

        const join = await api(ports.apiPort, 'POST', `/api/mp/rooms/${roomId}/join`, { token: 'goodB' });
        const lonely = await connectData(ports.dataPort);
        sockets.push(lonely);
        const lonelyReader = new Reader(lonely);
        lonely.write(`JOIN ${roomId} ${join.body.ticket}\n`);
        assert.equal(await lonelyReader.line(), 'ERR no-host');
        await lonelyReader.closePromise;

        // The failed guest gave its place back: a new ticket fits.
        const again = await api(ports.apiPort, 'POST', `/api/mp/rooms/${roomId}/join`, { token: 'goodB' });
        assert.equal(again.status, 200);

        // A host stream waits without an answer until a guest arrives.
        const host = await connectData(ports.dataPort);
        sockets.push(host);
        const hostReader = new Reader(host);
        host.write(`HOST ${roomId} ${hostSecret}\n`);
        await new Promise((resolve) => setTimeout(resolve, 50));
        assert.equal(hostReader.buffer.length, 0);

        const client = await connectData(ports.dataPort);
        sockets.push(client);
        const clientReader = new Reader(client);
        client.write(`JOIN ${roomId} ${again.body.ticket}\n`);
        assert.equal(await hostReader.line(), 'OK');
        assert.equal(await clientReader.line(), 'OK');

        const closes = Promise.all([hostReader.closePromise, clientReader.closePromise]);
        host.destroy();
        await closes;
    } finally {
        for (const socket of sockets) socket.destroy();
        await relay.close();
    }
});

test('site answer: validate-token nested user and flat shapes', () => {
    assert.equal(accountFromSiteAnswer({ valid: false }), null);
    assert.equal(accountFromSiteAnswer({ valid: true }), null);
    assert.equal(accountFromSiteAnswer({ valid: true, user: { email: 'x@example.com' } }), null);
    assert.deepEqual(
        accountFromSiteAnswer({
            valid: true,
            user: { id: 7, username: 'Davydov', email: 'd@example.com', role: 'manager', position: 'Инженер' },
        }),
        { username: 'Davydov', email: 'd@example.com', role: 'manager', position: 'Инженер' },
    );
    assert.deepEqual(accountFromSiteAnswer({ valid: true, username: 'Old', role: 'player' }), {
        username: 'Old',
        email: '',
        role: 'player',
        position: '',
    });
});

test('api: validator outages are 503 and never leak a token', async () => {
    const { relay, ports } = await makeRelay({
        validator: async () => {
            throw new Error('site down');
        },
    });
    try {
        const response = await api(ports.apiPort, 'GET', '/api/mp/rooms', { token: 'secret-token' });
        assert.equal(response.status, 503);
        assert.equal(response.body.error.code, 'auth_unavailable');
        assert.ok(!response.text.includes('secret-token'));
    } finally {
        await relay.close();
    }
});
