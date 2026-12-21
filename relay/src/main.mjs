// Entry point of the relay service: configuration from the environment,
// TLS certificates from disk, a graceful stop on SIGTERM/SIGINT.

import { readFile } from 'node:fs/promises';

import { RoomRegistry } from './rooms.mjs';
import { createRelay, makeSiteValidator } from './server.mjs';

function integer(name, fallback, min, max) {
    const raw = process.env[name];
    if (raw === undefined || raw === '') return fallback;
    const value = Number(raw);
    if (!Number.isInteger(value) || value < min || value > max) {
        throw new Error(`${name} must be an integer from ${min} to ${max}`);
    }
    return value;
}

async function main() {
    const certPath = process.env.RELAY_TLS_CERT;
    const keyPath = process.env.RELAY_TLS_KEY;
    if (!certPath || !keyPath) throw new Error('RELAY_TLS_CERT and RELAY_TLS_KEY are required');
    const publicHost = process.env.RELAY_PUBLIC_HOST;
    if (!publicHost) throw new Error('RELAY_PUBLIC_HOST is required');
    const apiPort = integer('RELAY_API_PORT', 18444, 1, 65535);
    const dataPort = integer('RELAY_DATA_PORT', 18445, 0, 65535);
    const nativeDataPort = integer('RELAY_NATIVE_DATA_PORT', 18446, 0, 65535);
    const siteBaseUrl = process.env.SITE_BASE_URL ?? 'https://dark-team.ru';

    const [cert, key] = await Promise.all([readFile(certPath), readFile(keyPath)]);
    const registry = new RoomRegistry({
        roomTtlMs: integer('RELAY_ROOM_TTL_MS', 45_000, 5_000, 600_000),
        ticketTtlMs: integer('RELAY_TICKET_TTL_MS', 60_000, 5_000, 600_000),
        maxRooms: integer('RELAY_MAX_ROOMS', 200, 1, 10_000),
        maxRoomsPerAccount: integer('RELAY_MAX_ROOMS_PER_ACCOUNT', 3, 1, 100),
        defaultMaxPlayers: integer('RELAY_DEFAULT_MAX_PLAYERS', 16, 2, 256),
        maxPlayersLimit: integer('RELAY_MAX_PLAYERS_LIMIT', 32, 2, 256),
    });

    const relay = createRelay({
        tls: { cert, key },
        publicHost,
        bindAddress: process.env.RELAY_BIND ?? '0.0.0.0',
        apiPort,
        dataPort,
        nativeDataPort,
        validator: makeSiteValidator({ siteBaseUrl, timeoutMs: integer('RELAY_SITE_TIMEOUT_MS', 8_000, 1_000, 60_000) }),
        registry,
        pairTimeoutMs: integer('RELAY_PAIR_TIMEOUT_MS', 5_000, 500, 120_000),
        authCacheTtlMs: integer('RELAY_AUTH_CACHE_MS', 30_000, 0, 600_000),
        sweepIntervalMs: integer('RELAY_SWEEP_INTERVAL_MS', 2_000, 250, 60_000),
    });

    const ports = await relay.listen();
    console.log(`openrts-relay listening: api ${ports.apiPort}, data ${ports.dataPort}, native ${ports.nativeDataPort}, public host ${publicHost}`);
    console.log(`room TTL ${registry.roomTtlMs} ms, ticket TTL ${registry.ticketTtlMs} ms, max rooms ${registry.maxRooms}`);

    let stopping = false;
    const stop = async (signal) => {
        if (stopping) return;
        stopping = true;
        console.log(`openrts-relay stopping (${signal})`);
        await relay.close();
        process.exit(0);
    };
    process.on('SIGTERM', () => void stop('SIGTERM'));
    process.on('SIGINT', () => void stop('SIGINT'));
}

main().catch((error) => {
    console.error(`openrts-relay failed: ${error?.message ?? error}`);
    process.exit(1);
});
