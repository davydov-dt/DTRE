// The room registry of the openRTS relay: ephemeral rooms created by a host's
// account, public rooms listed, private rooms reachable by their code only,
// one-time join tickets and the host's secret for data connections.
// Pure state with an injected clock and random source; no sockets here.

import { randomBytes, timingSafeEqual } from 'node:crypto';

export const ROOM_ID_ALPHABET = '0123456789ABCDEFGHJKMNPQRSTVWXYZ';
export const ROOM_ID_LENGTH = 8;

// Crockford-style: lower case is accepted, O becomes 0, I and L become 1.
export function normalizeRoomId(text) {
    if (typeof text !== 'string') return '';
    let out = '';
    for (const raw of text.trim().toUpperCase()) {
        const c = raw === 'O' ? '0' : raw === 'I' || raw === 'L' ? '1' : raw;
        if (!ROOM_ID_ALPHABET.includes(c)) return '';
        out += c;
    }
    return out.length === ROOM_ID_LENGTH ? out : '';
}

export class RelayError extends Error {
    constructor(status, code, message) {
        super(message);
        this.name = 'RelayError';
        this.status = status;
        this.code = code;
    }
}

function requiredText(value, field, maxLength) {
    if (typeof value !== 'string') throw new RelayError(400, 'bad_request', `${field} must be a string`);
    const text = value.trim();
    if (!text) throw new RelayError(400, 'bad_request', `${field} must not be empty`);
    if (text.length > maxLength) throw new RelayError(400, 'bad_request', `${field} is too long`);
    return text;
}

function optionalText(value, field, maxLength) {
    if (value === undefined || value === null) return '';
    if (typeof value !== 'string') throw new RelayError(400, 'bad_request', `${field} must be a string`);
    const text = value.trim();
    if (text.length > maxLength) throw new RelayError(400, 'bad_request', `${field} is too long`);
    return text;
}

function secretsEqual(a, b) {
    const left = Buffer.from(String(a));
    const right = Buffer.from(String(b));
    return left.length === right.length && timingSafeEqual(left, right);
}

export class RoomRegistry {
    constructor(options = {}) {
        this.now = options.now ?? (() => Date.now());
        this.randomBytes = options.randomBytes ?? randomBytes;
        this.roomTtlMs = options.roomTtlMs ?? 45_000;
        this.ticketTtlMs = options.ticketTtlMs ?? 60_000;
        this.maxRooms = options.maxRooms ?? 200;
        this.maxRoomsPerAccount = options.maxRoomsPerAccount ?? 3;
        this.maxPlayersLimit = options.maxPlayersLimit ?? 32;
        this.defaultMaxPlayers = options.defaultMaxPlayers ?? 16;
        this.rooms = new Map();
        this.tickets = new Map();
    }

    nextRoomId() {
        for (;;) {
            const bytes = this.randomBytes(ROOM_ID_LENGTH);
            let id = '';
            for (let i = 0; i < ROOM_ID_LENGTH; ++i) id += ROOM_ID_ALPHABET[bytes[i] % ROOM_ID_ALPHABET.length];
            if (!this.rooms.has(id)) return id;
        }
    }

    sweep() {
        const now = this.now();
        const expiredRooms = [];
        for (const [id, room] of this.rooms) {
            if (room.expiresAt <= now) {
                this.rooms.delete(id);
                expiredRooms.push(id);
            }
        }
        for (const [ticket, entry] of this.tickets) {
            if (entry.expiresAt <= now || !this.rooms.has(entry.roomId)) {
                this.tickets.delete(ticket);
                const room = this.rooms.get(entry.roomId);
                if (room && entry.reserved && room.reserved > 0) room.reserved -= 1;
            }
        }
        return expiredRooms;
    }

    createRoom(account, input = {}) {
        this.sweep();
        const username = account?.username;
        if (!username) throw new RelayError(401, 'unauthorized', 'account is required');
        const visibility = input.visibility === undefined ? 'private' : input.visibility;
        if (visibility !== 'private' && visibility !== 'public') {
            throw new RelayError(400, 'bad_request', 'visibility must be private or public');
        }
        const title = requiredText(input.title, 'title', 80);
        const route = requiredText(input.route, 'route', 64);
        let maxPlayers = this.defaultMaxPlayers;
        if (input.maxPlayers !== undefined) {
            if (!Number.isInteger(input.maxPlayers) || input.maxPlayers < 2 || input.maxPlayers > this.maxPlayersLimit) {
                throw new RelayError(400, 'bad_request', `maxPlayers must be an integer from 2 to ${this.maxPlayersLimit}`);
            }
            maxPlayers = input.maxPlayers;
        }
        if (this.rooms.size >= this.maxRooms) throw new RelayError(503, 'busy', 'too many rooms');
        let owned = 0;
        for (const room of this.rooms.values()) {
            if (room.host === username) {
                owned += 1;
                if (owned >= this.maxRoomsPerAccount) {
                    throw new RelayError(409, 'too_many_rooms', 'too many rooms of this account');
                }
            }
        }
        const now = this.now();
        const room = {
            id: this.nextRoomId(),
            host: username,
            hostSecret: this.randomBytes(24).toString('base64url'),
            visibility,
            title,
            route,
            protocol: optionalText(input.protocol, 'protocol', 16),
            gameVersion: optionalText(input.gameVersion, 'gameVersion', 32),
            routeHash: optionalText(input.routeHash, 'routeHash', 64),
            maxPlayers,
            players: 0,
            reserved: 0,
            createdAt: now,
            updatedAt: now,
            expiresAt: now + this.roomTtlMs,
        };
        this.rooms.set(room.id, room);
        return { room, hostSecret: room.hostSecret };
    }

    // The public description of a room: never the host secret or tickets.
    summary(room) {
        return {
            roomId: room.id,
            visibility: room.visibility,
            title: room.title,
            route: room.route,
            host: room.host,
            players: room.players,
            maxPlayers: room.maxPlayers,
            protocol: room.protocol,
            gameVersion: room.gameVersion,
            routeHash: room.routeHash,
            createdAt: room.createdAt,
            updatedAt: room.updatedAt,
        };
    }

    listPublic() {
        this.sweep();
        return [...this.rooms.values()]
            .filter((room) => room.visibility === 'public')
            .sort((a, b) => b.updatedAt - a.updatedAt)
            .map((room) => this.summary(room));
    }

    getRoom(roomId) {
        const id = normalizeRoomId(roomId);
        const room = this.rooms.get(id);
        if (!room) return null;
        if (room.expiresAt <= this.now()) {
            this.sweep();
            return null;
        }
        return room;
    }

    ownRoom(roomId, account) {
        this.sweep();
        const room = this.getRoom(roomId);
        if (!room) throw new RelayError(404, 'not_found', 'room not found');
        if (!account?.username || room.host !== account.username) {
            throw new RelayError(403, 'forbidden', 'not the host of this room');
        }
        return room;
    }

    heartbeat(roomId, account) {
        const room = this.ownRoom(roomId, account);
        const now = this.now();
        room.updatedAt = now;
        room.expiresAt = now + this.roomTtlMs;
        return room;
    }

    closeRoom(roomId, account) {
        const room = this.ownRoom(roomId, account);
        this.rooms.delete(room.id);
        for (const [ticket, entry] of this.tickets) {
            if (entry.roomId === room.id) this.tickets.delete(ticket);
        }
        return room;
    }

    issueTicket(roomId, account) {
        this.sweep();
        const room = this.getRoom(roomId);
        // The same answer for a missing and a private room: a private code is
        // not confirmed to anyone who does not know it already.
        if (!room) throw new RelayError(404, 'not_found', 'room not found');
        if (!account?.username) throw new RelayError(401, 'unauthorized', 'account is required');
        if (room.players + room.reserved >= room.maxPlayers) {
            throw new RelayError(409, 'full', 'room is full');
        }
        const ticket = this.randomBytes(24).toString('base64url');
        const expiresAt = this.now() + this.ticketTtlMs;
        this.tickets.set(ticket, { roomId: room.id, username: account.username, expiresAt, reserved: true });
        room.reserved += 1;
        return { room, ticket, expiresAt };
    }

    // The data connection's JOIN line: a ticket works once, before its expiry.
    consumeTicket(roomId, ticket) {
        const id = normalizeRoomId(roomId);
        const entry = this.tickets.get(ticket);
        if (!entry || entry.roomId !== id || entry.expiresAt <= this.now()) return null;
        this.tickets.delete(ticket);
        const room = this.getRoom(id);
        if (!room) return null;
        return { room, username: entry.username };
    }

    // A consumed ticket whose stream failed before pairing gives its place back.
    releaseReservation(roomId) {
        const room = typeof roomId === 'string' ? this.rooms.get(normalizeRoomId(roomId)) : roomId;
        if (room && room.reserved > 0) room.reserved -= 1;
    }

    playerJoined(roomId) {
        const room = typeof roomId === 'string' ? this.rooms.get(normalizeRoomId(roomId)) : roomId;
        if (!room) return;
        if (room.reserved > 0) room.reserved -= 1;
        room.players += 1;
    }

    playerLeft(roomId) {
        const room = typeof roomId === 'string' ? this.rooms.get(normalizeRoomId(roomId)) : roomId;
        if (room && room.players > 0) room.players -= 1;
    }

    authorizeHost(roomId, hostSecret) {
        this.sweep();
        const room = this.getRoom(roomId);
        if (!room || typeof hostSecret !== 'string' || !secretsEqual(room.hostSecret, hostSecret)) return null;
        return room;
    }

    stats() {
        this.sweep();
        let reserved = 0;
        let players = 0;
        for (const room of this.rooms.values()) {
            reserved += room.reserved;
            players += room.players;
        }
        return { rooms: this.rooms.size, players, reserved, tickets: this.tickets.size };
    }
}
