// The openRTS relay service: a small HTTPS room API on the control port and a
// TLS byte pipe on the data port. Game traffic is opaque here: the relay only
// pairs a host stream with a guest's one-time ticket and copies bytes both
// ways. Room state is in memory; a restart drops the rooms and their streams.
//
// API (Authorization: Bearer <dark-team.ru account token>):
//   GET  /api/health
//   GET  /api/mp/rooms
//   POST /api/mp/rooms                    {visibility, title, route, ...}
//   POST /api/mp/rooms/<id>/heartbeat
//   POST /api/mp/rooms/<id>/join
//   POST /api/mp/rooms/<id>/close
//
// Data port (TLS, one text line first):
//   HOST <roomId> <hostSecret>\n          the relay answers OK\n when paired
//   JOIN <roomId> <ticket>\n              the relay answers OK\n when paired
// After OK\n the connection is the raw game protocol stream.

import { createHash } from 'node:crypto';
import https from 'node:https';
import net from 'node:net';
import tls from 'node:tls';

import { RelayError, RoomRegistry } from './rooms.mjs';

const HANDSHAKE_LINE_LIMIT = 512;
const HANDSHAKE_TIMEOUT_MS = 10_000;
const JSON_BODY_LIMIT = 8 * 1024;

// The site's answer to validate-token: {valid, user: {username, email,
// role, position}} (older answers had the fields at the top level). The
// username is how the relay names the room's host.
export function accountFromSiteAnswer(body) {
    if (!body || typeof body !== 'object' || body.valid !== true) return null;
    const nested = body.user && typeof body.user === 'object' && !Array.isArray(body.user) ? body.user : null;
    const pick = (...keys) => {
        for (const source of [nested, body]) {
            if (!source) continue;
            for (const key of keys) {
                if (typeof source[key] === 'string' && source[key]) return source[key];
            }
        }
        return '';
    };
    const username = pick('username', 'nickname', 'name');
    if (!username) return null;
    return { username, email: pick('email'), role: pick('role'), position: pick('position') };
}

export function makeSiteValidator(options = {}) {
    const siteBaseUrl = (options.siteBaseUrl ?? 'https://dark-team.ru').replace(/\/+$/, '');
    const timeoutMs = options.timeoutMs ?? 8_000;
    return async (token) => {
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), timeoutMs);
        try {
            const response = await fetch(`${siteBaseUrl}/api/launcher/validate-token`, {
                method: 'POST',
                headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
                body: JSON.stringify({ token }),
                signal: controller.signal,
            });
            if (response.status === 401 || response.status === 403) return null;
            if (!response.ok) {
                const error = new Error(`the site answered ${response.status}`);
                error.unavailable = true;
                throw error;
            }
            let body;
            try {
                body = await response.json();
            } catch {
                return null;
            }
            return accountFromSiteAnswer(body);
        } catch (error) {
            if (error && error.unavailable) throw error;
            const wrapped = new Error(`site is unreachable: ${error?.message ?? 'error'}`);
            wrapped.unavailable = true;
            throw wrapped;
        } finally {
            clearTimeout(timer);
        }
    };
}

function sendJson(response, status, value) {
    const text = JSON.stringify(value);
    response.writeHead(status, {
        'Content-Type': 'application/json; charset=utf-8',
        'Content-Length': Buffer.byteLength(text),
        'Cache-Control': 'no-store',
    });
    response.end(text);
}

function sendError(response, error) {
    const status = error instanceof RelayError ? error.status : 500;
    const code = error instanceof RelayError ? error.code : 'internal';
    const message = error instanceof RelayError ? error.message : 'internal relay error';
    sendJson(response, status, { error: { code, message } });
}

function readJsonBody(request) {
    return new Promise((resolve, reject) => {
        const chunks = [];
        let size = 0;
        request.on('data', (chunk) => {
            size += chunk.length;
            if (size > JSON_BODY_LIMIT) {
                reject(new RelayError(413, 'too_large', 'request body is too large'));
                request.destroy();
                return;
            }
            chunks.push(chunk);
        });
        request.on('end', () => {
            if (size === 0) {
                resolve({});
                return;
            }
            try {
                const parsed = JSON.parse(Buffer.concat(chunks).toString('utf8'));
                if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) {
                    reject(new RelayError(400, 'bad_request', 'JSON object expected'));
                    return;
                }
                resolve(parsed);
            } catch {
                reject(new RelayError(400, 'bad_request', 'invalid JSON'));
            }
        });
        request.on('error', reject);
    });
}

function readHandshakeLine(socket, timeoutMs) {
    return new Promise((resolve, reject) => {
        let buffer = Buffer.alloc(0);
        let settled = false;
        const timer = setTimeout(() => finish(new RelayError(408, 'timeout', 'handshake timed out')), timeoutMs);
        function finish(error, line, rest) {
            if (settled) return;
            settled = true;
            clearTimeout(timer);
            socket.off('data', onData);
            socket.off('close', onClose);
            socket.off('error', onError);
            if (error) {
                reject(error);
                return;
            }
            socket.pause();
            resolve({ line, rest });
        }
        function onData(chunk) {
            buffer = buffer.length === 0 ? chunk : Buffer.concat([buffer, chunk]);
            const newline = buffer.indexOf(0x0a);
            if (newline >= 0) {
                let line = buffer.subarray(0, newline).toString('utf8');
                if (line.endsWith('\r')) line = line.slice(0, -1);
                finish(null, line, buffer.subarray(newline + 1));
                return;
            }
            if (buffer.length > HANDSHAKE_LINE_LIMIT) finish(new RelayError(400, 'bad_handshake', 'handshake line is too long'));
        }
        function onClose() {
            finish(new RelayError(400, 'closed', 'connection closed during handshake'));
        }
        function onError() {
            finish(new RelayError(400, 'closed', 'connection error during handshake'));
        }
        socket.on('data', onData);
        socket.on('close', onClose);
        socket.on('error', onError);
    });
}

export function createRelay(options) {
    const tlsOptions = { key: options.tls.key, cert: options.tls.cert, minVersion: 'TLSv1.2' };
    const publicHost = options.publicHost;
    const bindAddress = options.bindAddress ?? '0.0.0.0';
    const configuredDataPort = options.dataPort;
    // The native game speaks plain TCP to the relay (docs/net.md has no TLS
    // stack of its own): the same byte protocol on its own port, TLS stays
    // for clients that can use it.
    const configuredNativeDataPort = options.nativeDataPort ?? 0;
    const apiPort = options.apiPort ?? 0;
    const log = options.log ?? ((line) => console.log(`${new Date().toISOString()} ${line}`));
    const pairTimeoutMs = options.pairTimeoutMs ?? 5_000;
    const authCacheTtlMs = options.authCacheTtlMs ?? 30_000;
    const sweepIntervalMs = options.sweepIntervalMs ?? 2_000;
    const validator = options.validator ?? makeSiteValidator({ siteBaseUrl: options.siteBaseUrl, timeoutMs: options.siteTimeoutMs });
    const registry = options.registry ?? new RoomRegistry(options.registryOptions);

    const runtimes = new Map();
    const authCache = new Map();
    const dataSockets = new Set();

    function dataPort() {
        const address = dataServer.address();
        return address && typeof address === 'object' ? address.port : configuredDataPort;
    }

    function nativeDataPort() {
        if (!nativeDataServer) return 0;
        const address = nativeDataServer.address();
        return address && typeof address === 'object' ? address.port : configuredNativeDataPort;
    }

    async function authenticate(token) {
        if (!token || token.length > 1024) throw new RelayError(401, 'unauthorized', 'account token is required');
        const key = createHash('sha256').update(token).digest('hex');
        const now = Date.now();
        const hit = authCache.get(key);
        if (hit && hit.expiresAt > now) return hit.account;
        let account;
        try {
            account = await validator(token);
        } catch {
            throw new RelayError(503, 'auth_unavailable', 'account service is unavailable');
        }
        if (!account || typeof account.username !== 'string' || !account.username) {
            throw new RelayError(401, 'unauthorized', 'account token is not valid');
        }
        if (authCache.size > 2000) {
            for (const [entryKey, entry] of authCache) {
                if (entry.expiresAt <= now) authCache.delete(entryKey);
            }
            if (authCache.size > 2000) authCache.clear();
        }
        authCache.set(key, { account, expiresAt: now + authCacheTtlMs });
        return account;
    }

    async function handleApi(request, response) {
        const url = new URL(request.url ?? '/', 'https://relay.invalid');
        const pathname = url.pathname;
        if (pathname === '/api/health' && request.method === 'GET') {
            const stats = registry.stats();
            let tunnels = 0;
            let waitingHosts = 0;
            let waitingClients = 0;
            for (const runtime of runtimes.values()) {
                tunnels += runtime.pairs.size;
                waitingHosts += runtime.hostQueue.length;
                waitingClients += runtime.clientQueue.length;
            }
            sendJson(response, 200, { ok: true, rooms: stats.rooms, players: stats.players, tunnels, waitingHosts, waitingClients });
            return;
        }
        const header = request.headers.authorization ?? '';
        const match = /^Bearer\s+(.+)$/i.exec(header);
        if (!match) throw new RelayError(401, 'unauthorized', 'Authorization: Bearer <token> is required');
        const account = await authenticate(match[1].trim());

        if (pathname === '/api/mp/rooms') {
            if (request.method === 'GET') {
                sendJson(response, 200, { rooms: registry.listPublic(), now: Date.now() });
                return;
            }
            if (request.method === 'POST') {
                const body = await readJsonBody(request);
                const { room, hostSecret } = registry.createRoom(account, body);
                log(`room ${room.id} created by ${account.username} (${room.visibility})`);
                sendJson(response, 201, {
                    roomId: room.id,
                    hostSecret,
                    visibility: room.visibility,
                    expiresAt: room.expiresAt,
                    dataHost: publicHost,
                    dataPort: dataPort(),
                    nativeDataPort: nativeDataPort(),
                });
                return;
            }
            throw new RelayError(405, 'method_not_allowed', 'method not allowed');
        }

        const roomMatch = /^\/api\/mp\/rooms\/([^/]+)\/(join|heartbeat|close)$/.exec(pathname);
        if (roomMatch && request.method === 'POST') {
            const roomId = roomMatch[1];
            const action = roomMatch[2];
            if (action === 'join') {
                const { room, ticket, expiresAt } = registry.issueTicket(roomId, account);
                sendJson(response, 200, {
                    roomId: room.id,
                    ticket,
                    expiresAt,
                    dataHost: publicHost,
                    dataPort: dataPort(),
                    nativeDataPort: nativeDataPort(),
                });
                return;
            }
            if (action === 'heartbeat') {
                const room = registry.heartbeat(roomId, account);
                sendJson(response, 200, {
                    ok: true,
                    expiresAt: room.expiresAt,
                    players: room.players,
                    maxPlayers: room.maxPlayers,
                });
                return;
            }
            if (action === 'close') {
                const room = registry.closeRoom(roomId, account);
                closeRoomRuntime(room.id);
                log(`room ${room.id} closed by ${account.username}`);
                sendJson(response, 200, { ok: true });
                return;
            }
        }
        if (roomMatch) throw new RelayError(405, 'method_not_allowed', 'method not allowed');
        throw new RelayError(404, 'not_found', 'not found');
    }

    const apiServer = https.createServer(tlsOptions, (request, response) => {
        handleApi(request, response).catch((error) => {
            if (!(error instanceof RelayError)) log(`api error: ${error?.message ?? 'unknown'}`);
            if (!response.headersSent) sendError(response, error);
            else response.destroy();
        });
    });

    function getRuntime(roomId) {
        let runtime = runtimes.get(roomId);
        if (!runtime) {
            runtime = { hostQueue: [], clientQueue: [], pairs: new Set(), sockets: new Set(), closed: false };
            runtimes.set(roomId, runtime);
        }
        return runtime;
    }

    function cleanupRuntime(roomId) {
        const runtime = runtimes.get(roomId);
        if (!runtime) return;
        if (runtime.hostQueue.length === 0 && runtime.clientQueue.length === 0 && runtime.pairs.size === 0 && runtime.sockets.size === 0) {
            runtimes.delete(roomId);
        }
    }

    function closeRoomRuntime(roomId) {
        const runtime = runtimes.get(roomId);
        if (!runtime) return;
        runtime.closed = true;
        for (const entry of runtime.clientQueue) {
            if (entry.timer) clearTimeout(entry.timer);
        }
        for (const socket of runtime.sockets) socket.destroy();
        runtimes.delete(roomId);
    }

    function rejectSocket(socket, code) {
        socket.on('error', () => {});
        socket.end(`ERR ${code}\n`);
        setTimeout(() => socket.destroy(), 1_000).unref();
    }

    function pair(room, runtime, hostEntry, clientEntry) {
        const hostSocket = hostEntry.socket;
        const clientSocket = clientEntry.socket;
        clientEntry.paired = true;
        hostEntry.paired = true;
        if (clientEntry.timer) {
            clearTimeout(clientEntry.timer);
            clientEntry.timer = null;
        }
        registry.playerJoined(room);
        const pairState = { host: hostSocket, client: clientSocket, room, closed: false };
        runtime.pairs.add(pairState);
        const endPair = () => {
            if (pairState.closed) return;
            pairState.closed = true;
            runtime.pairs.delete(pairState);
            hostSocket.destroy();
            clientSocket.destroy();
            registry.playerLeft(room);
            cleanupRuntime(room.id);
        };
        hostSocket.once('close', endPair);
        clientSocket.once('close', endPair);
        hostSocket.on('error', () => {});
        clientSocket.on('error', () => {});
        hostSocket.write('OK\n');
        clientSocket.write('OK\n');
        if (clientEntry.rest && clientEntry.rest.length > 0) hostSocket.write(clientEntry.rest);
        if (hostEntry.rest && hostEntry.rest.length > 0) clientSocket.write(hostEntry.rest);
        hostSocket.pipe(clientSocket);
        clientSocket.pipe(hostSocket);
    }

    function tryPair(roomId) {
        const runtime = runtimes.get(roomId);
        if (!runtime || runtime.closed) return;
        const room = registry.getRoom(roomId);
        if (!room) {
            closeRoomRuntime(roomId);
            return;
        }
        while (runtime.hostQueue.length > 0 && runtime.clientQueue.length > 0) {
            const hostEntry = runtime.hostQueue.shift();
            const clientEntry = runtime.clientQueue.shift();
            if (clientEntry.timer) {
                clearTimeout(clientEntry.timer);
                clientEntry.timer = null;
            }
            if (hostEntry.socket.destroyed) continue;
            if (clientEntry.socket.destroyed) {
                registry.releaseReservation(room);
                continue;
            }
            pair(room, runtime, hostEntry, clientEntry);
        }
        cleanupRuntime(roomId);
    }

    function onClientGone(roomId, runtime, entry) {
        const index = runtime.clientQueue.indexOf(entry);
        if (index >= 0) runtime.clientQueue.splice(index, 1);
        if (entry.timer) {
            clearTimeout(entry.timer);
            entry.timer = null;
        }
        if (!entry.paired && entry.reserved) {
            entry.reserved = false;
            registry.releaseReservation(roomId);
        }
        cleanupRuntime(roomId);
    }

    function onHostGone(roomId, runtime, entry) {
        const index = runtime.hostQueue.indexOf(entry);
        if (index >= 0) runtime.hostQueue.splice(index, 1);
        cleanupRuntime(roomId);
    }

    async function onDataConnection(socket) {
        socket.on('error', () => {});
        socket.setNoDelay(true);
        dataSockets.add(socket);
        socket.once('close', () => dataSockets.delete(socket));
        let handshake;
        try {
            handshake = await readHandshakeLine(socket, HANDSHAKE_TIMEOUT_MS);
        } catch {
            socket.destroy();
            return;
        }
        const { line, rest } = handshake;
        const parts = line.trim().split(/\s+/);
        if (parts.length !== 3 || (parts[0] !== 'HOST' && parts[0] !== 'JOIN')) {
            rejectSocket(socket, 'bad-handshake');
            return;
        }
        const [, rawRoomId, credential] = parts;
        if (parts[0] === 'HOST') {
            const room = registry.authorizeHost(rawRoomId, credential);
            if (!room) {
                rejectSocket(socket, 'auth');
                return;
            }
            const runtime = getRuntime(room.id);
            if (runtime.closed) {
                rejectSocket(socket, 'closed');
                return;
            }
            const entry = { socket, rest, paired: false, reserved: false, timer: null };
            socket.on('error', () => {});
            socket.once('close', () => {
                runtime.sockets.delete(socket);
                if (!entry.paired) onHostGone(room.id, runtime, entry);
                cleanupRuntime(room.id);
            });
            runtime.sockets.add(socket);
            runtime.hostQueue.push(entry);
            tryPair(room.id);
            return;
        }
        const consumed = registry.consumeTicket(rawRoomId, credential);
        if (!consumed) {
            rejectSocket(socket, 'join');
            return;
        }
        const room = consumed.room;
        const runtime = getRuntime(room.id);
        if (runtime.closed) {
            registry.releaseReservation(room);
            rejectSocket(socket, 'closed');
            return;
        }
        const entry = { socket, rest, paired: false, reserved: true, timer: null };
        socket.on('error', () => {});
        socket.once('close', () => {
            runtime.sockets.delete(socket);
            if (!entry.paired) onClientGone(room.id, runtime, entry);
            cleanupRuntime(room.id);
        });
        runtime.sockets.add(socket);
        runtime.clientQueue.push(entry);
        entry.timer = setTimeout(() => {
            entry.timer = null;
            if (entry.paired) return;
            const index = runtime.clientQueue.indexOf(entry);
            if (index >= 0) runtime.clientQueue.splice(index, 1);
            if (entry.reserved) {
                entry.reserved = false;
                registry.releaseReservation(room.id);
            }
            rejectSocket(socket, 'no-host');
            cleanupRuntime(room.id);
        }, pairTimeoutMs);
        tryPair(room.id);
    }

    const dataServer = tls.createServer(tlsOptions, (socket) => {
        onDataConnection(socket).catch(() => socket.destroy());
    });
    const nativeDataServer = configuredNativeDataPort
        ? net.createServer((socket) => {
              onDataConnection(socket).catch(() => socket.destroy());
          })
        : null;

    const sweeper = setInterval(() => {
        for (const roomId of registry.sweep()) closeRoomRuntime(roomId);
    }, sweepIntervalMs);
    sweeper.unref();

    return {
        apiServer,
        dataServer,
        registry,
        get apiPort() {
            const address = apiServer.address();
            return address && typeof address === 'object' ? address.port : apiPort;
        },
        get dataPort() {
            return dataPort();
        },
        get nativeDataPort() {
            return nativeDataPort();
        },
        listen() {
            return new Promise((resolve, reject) => {
                const onError = (error) => reject(error);
                apiServer.once('error', onError);
                dataServer.once('error', onError);
                const finish = () => {
                    apiServer.off('error', onError);
                    dataServer.off('error', onError);
                    nativeDataServer?.off('error', onError);
                    resolve({ apiPort: this.apiPort, dataPort: this.dataPort, nativeDataPort: this.nativeDataPort });
                };
                apiServer.listen(apiPort, bindAddress, () => {
                    dataServer.listen(configuredDataPort, bindAddress, () => {
                        if (nativeDataServer) nativeDataServer.listen(configuredNativeDataPort, bindAddress, finish);
                        else finish();
                    });
                });
                nativeDataServer?.once('error', onError);
            });
        },
        async close() {
            clearInterval(sweeper);
            for (const roomId of [...runtimes.keys()]) closeRoomRuntime(roomId);
            for (const socket of dataSockets) socket.destroy();
            apiServer.closeAllConnections?.();
            if (nativeDataServer) nativeDataServer.closeAllConnections?.();
            await Promise.all([
                new Promise((resolve) => apiServer.close(() => resolve())),
                new Promise((resolve) => dataServer.close(() => resolve())),
                nativeDataServer ? new Promise((resolve) => nativeDataServer.close(() => resolve())) : Promise.resolve(),
            ]);
        },
    };
}
