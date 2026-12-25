import assert from 'node:assert/strict';
import test from 'node:test';

import { normalizeRoomId, RelayError, RoomRegistry } from '../src/rooms.mjs';

const ALICE = { username: 'Alice' };
const BOB = { username: 'Bob' };
const CAROL = { username: 'Carol' };

function makeRegistry(options = {}) {
    let now = 1_000_000;
    const registry = new RoomRegistry({ now: () => now, ...options });
    return { registry, advance: (ms) => (now += ms), at: () => now };
}

test('normalizeRoomId maps Crockford look-alikes and rejects bad codes', () => {
    assert.equal(normalizeRoomId(' abcd-efgh '), '');
    assert.equal(normalizeRoomId('0123-4567'), '');
    assert.equal(normalizeRoomId('o1il2345'), '01112345');
    assert.equal(normalizeRoomId('01234567'), '01234567');
    assert.equal(normalizeRoomId('0123456'), '');
    assert.equal(normalizeRoomId('0123456U'), '');
    assert.equal(normalizeRoomId(123), '');
});

test('rooms: private hidden, public listed, secrets never listed', () => {
    const { registry } = makeRegistry();
    const priv = registry.createRoom(ALICE, { visibility: 'private', title: 'Friends', route: 'Kuban_RTS' });
    const pub = registry.createRoom(BOB, {
        visibility: 'public',
        title: 'Evening run',
        route: 'Kuban_RTS',
        maxPlayers: 8,
        protocol: '2',
        gameVersion: '0.75.0',
        routeHash: 'abc123',
    });
    assert.match(priv.room.id, /^[0-9A-HJKMNP-TV-Z]{8}$/);
    assert.ok(priv.hostSecret.length >= 32);
    assert.notEqual(priv.hostSecret, pub.hostSecret);
    const listed = registry.listPublic();
    assert.equal(listed.length, 1);
    assert.equal(listed[0].roomId, pub.room.id);
    assert.equal(listed[0].host, 'Bob');
    assert.equal(listed[0].players, 0);
    assert.equal(listed[0].maxPlayers, 8);
    assert.equal(listed[0].routeHash, 'abc123');
    const text = JSON.stringify(listed);
    assert.ok(!text.includes('hostSecret'));
    assert.ok(!text.includes(pub.hostSecret));
    assert.ok(!text.includes(priv.room.id));
});

test('rooms: validation errors are clear', () => {
    const { registry } = makeRegistry();
    for (const [input, code] of [
        [{ visibility: 'hidden', title: 'x', route: 'r' }, 'bad_request'],
        [{ visibility: 'public', title: '   ', route: 'r' }, 'bad_request'],
        [{ visibility: 'public', title: 'x', route: '' }, 'bad_request'],
        [{ visibility: 'public', title: 'x', route: 'r', maxPlayers: 0 }, 'bad_request'],
        [{ visibility: 'public', title: 'x', route: 'r', maxPlayers: 33 }, 'bad_request'],
        [{ visibility: 'public', title: 'x', route: 'r', maxPlayers: 2.5 }, 'bad_request'],
        [{ visibility: 'public', title: 'x'.repeat(81), route: 'r' }, 'bad_request'],
    ]) {
        assert.throws(
            () => registry.createRoom(ALICE, input),
            (error) => error instanceof RelayError && error.code === code,
        );
    }
    // A room of two people: the host and one guest.
    assert.equal(registry.createRoom(ALICE, { visibility: 'public', title: 'two', route: 'r', maxPlayers: 1 }).room.maxPlayers, 1);
    assert.throws(() => registry.createRoom({}, { title: 'x', route: 'r' }), (error) => error.status === 401);
});

test('rooms: heartbeat extends expiry, ttl expires rooms, ownership is checked', () => {
    const { registry, advance } = makeRegistry({ roomTtlMs: 45_000 });
    const { room } = registry.createRoom(ALICE, { visibility: 'public', title: 'A', route: 'R' });
    advance(30_000);
    assert.equal(registry.heartbeat(room.id, ALICE).expiresAt, 1_000_000 + 30_000 + 45_000);
    assert.throws(() => registry.heartbeat(room.id, BOB), (error) => error.status === 403);
    assert.throws(() => registry.closeRoom(room.id, BOB), (error) => error.status === 403);
    advance(50_000);
    assert.deepEqual(registry.listPublic(), []);
    assert.equal(registry.getRoom(room.id), null);
    assert.equal(registry.authorizeHost(room.id, room.hostSecret), null);
});

test('rooms: per-account and global limits', () => {
    const { registry } = makeRegistry({ maxRooms: 3, maxRoomsPerAccount: 2 });
    registry.createRoom(ALICE, { title: '1', route: 'R' });
    registry.createRoom(ALICE, { title: '2', route: 'R' });
    assert.throws(
        () => registry.createRoom(ALICE, { title: '3', route: 'R' }),
        (error) => error.code === 'too_many_rooms',
    );
    registry.createRoom(BOB, { title: '3', route: 'R' });
    assert.throws(() => registry.createRoom(CAROL, { title: '4', route: 'R' }), (error) => error.code === 'busy');
});

test('rooms: host secret authorizes host streams only for its room', () => {
    const { registry } = makeRegistry();
    const { room, hostSecret } = registry.createRoom(ALICE, { title: 'A', route: 'R' });
    assert.equal(registry.authorizeHost(room.id.toLowerCase(), hostSecret), room);
    assert.equal(registry.authorizeHost(room.id, 'wrong'), null);
    const other = registry.createRoom(BOB, { title: 'B', route: 'R' });
    assert.equal(registry.authorizeHost(other.room.id, hostSecret), null);
});

test('rooms: tickets are one-time, bound to room, expire and respect capacity', () => {
    const { registry, advance } = makeRegistry({ ticketTtlMs: 60_000, roomTtlMs: 600_000 });
    const { room } = registry.createRoom(ALICE, { title: 'A', route: 'R', maxPlayers: 2 });
    const first = registry.issueTicket(room.id.toLowerCase(), BOB);
    const second = registry.issueTicket(room.id, CAROL);
    assert.throws(() => registry.issueTicket(room.id, BOB), (error) => error.code === 'full');
    const consumed = registry.consumeTicket(room.id, first.ticket);
    assert.equal(consumed.room, room);
    assert.equal(consumed.username, 'Bob');
    assert.equal(registry.consumeTicket(room.id, first.ticket), null);
    assert.equal(registry.consumeTicket(room.id, second.ticket + 'x'), null);
    registry.playerJoined(room);
    assert.equal(room.players, 1);
    assert.equal(room.reserved, 1);
    // Bob leaves, Carol's ticket is still outstanding: a new ticket fits.
    registry.playerLeft(room);
    assert.equal(room.players, 0);
    assert.equal(room.reserved, 1);
    registry.issueTicket(room.id, BOB);
    assert.equal(room.reserved, 2);
    // An expired unused ticket frees its place.
    advance(61_000);
    registry.sweep();
    assert.equal(room.reserved, 0);
    assert.equal(registry.consumeTicket(room.id, second.ticket), null);
    const third = registry.issueTicket(room.id, CAROL);
    assert.ok(third.ticket);
    // A consumed ticket that never paired can release its reservation.
    registry.consumeTicket(room.id, third.ticket);
    registry.releaseReservation(room);
    assert.equal(room.reserved, 0);
});

test('rooms: closing removes tickets and makes joins fail like an unknown room', () => {
    const { registry } = makeRegistry();
    const { room } = registry.createRoom(ALICE, { visibility: 'public', title: 'A', route: 'R' });
    const { ticket } = registry.issueTicket(room.id, BOB);
    registry.closeRoom(room.id, ALICE);
    assert.equal(registry.consumeTicket(room.id, ticket), null);
    assert.throws(() => registry.issueTicket(room.id, BOB), (error) => error.status === 404);
    assert.throws(() => registry.issueTicket('ZZZZZZZZ', BOB), (error) => error.status === 404);
});
