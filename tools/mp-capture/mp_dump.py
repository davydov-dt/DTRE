#!/usr/bin/env python3
"""Reads a capture written by mp_proxy.py --dump or by openrts-server's packet
dump (--packet-dump, the console's `packets on`, the window's "Packet dump";
<data>/packet_dumps/*.mpdump).

  mp_dump.py capture.bin                      every frame: time, direction, connection, id, length
  mp_dump.py capture.bin --ids 4603,4639 --hex  those ids, with their bodies in hex
  mp_dump.py capture.bin --counts             frames and bytes per id and direction
  mp_dump.py capture.bin --nested --ids 4603  also the nested packages inside the body
  mp_dump.py capture.bin --conn 3             one connection's frames (and its notes)
  mp_dump.py capture.bin --from 120 --to 180  a stretch of time (s from the start)

The server's dump also has kind 4 (server->client by UDP), kind 6 (a note:
the dump's start, a connection opened or closed and why) and kinds 7 and 8
(a protocol v2 message client->server and server->client: its varint type,
then its fields; the legacy envelopes are written as their packages), and
keeps only the id and length of the logins (a dispatcher's password), v2's
hello and the voice.

The capture holds real players' data when it is taken on a real server:
keep it out of the repository (*.bin here is ignored by git).
"""
import argparse
import struct
import sys

KINDS = {0: 'c->s', 1: 's->c', 2: 'relay a->b', 3: 'relay b->a', 4: 's->c udp', 6: 'note', 7: 'v2 c->s', 8: 'v2 s->c'}
NOTE = 6
V2 = (7, 8)
# Protocol v2's message types (include/openrts/net/v2/messages.hpp).
V2_NAMES = {1: 'hello', 2: 'welcome', 3: 'refuse', 4: 'bye', 5: 'ping', 6: 'pong', 7: 'legacy',
            16: 'train_structure', 17: 'train_gone', 18: 'structure_digest', 19: 'structure_ask', 20: 'radio_call',
            21: 'coupling_ask', 22: 'cut_ask', 23: 'structure_refused', 24: 'world', 25: 'mod_event',
            26: 'mod_event_latest', 27: 'mod_list', 28: 'mod_ask', 29: 'mod_part', 30: 'form_open',
            31: 'form_model', 32: 'form_close', 33: 'form_event', 34: 'form_closed', 35: 'world_objects',
            36: 'train_sound', 37: 'player_place', 38: 'junctions', 39: 'player_at'}


def varint(data, pos):
    value = shift = 0
    while pos < len(data):
        b = data[pos]
        pos += 1
        value |= (b & 0x7F) << shift
        if not b & 0x80:
            return value, pos
        shift += 7
    return None, pos


def frames(path):
    with open(path, 'rb') as f:
        if f.read(8) != b'MPDUMP1\0':
            sys.exit('%s: not an mp_proxy capture' % path)
        while True:
            head = f.read(17)
            if len(head) < 17:
                return
            t, kind, conn, n = struct.unpack('<dBII', head)
            data = f.read(n)
            if len(data) < n:
                return
            yield t, kind, conn, data


# Ids RTS nests inside other packages (docs/reverse/multiplayer-protocol.md).
NESTED = {0x4604, 0x460A, 0x460C, 0x460E, 0x460F, 0x4621, 0x4625, 0x4626, 0x4628, 0x4629,
          0x462A, 0x462B, 0x462C, 0x4631, 0x4638, 0x463B, 0x463E}


def nested(body, depth=1, out=None):
    """Packages inside a body: u16 id, u32 length (counting these 6 bytes), body.
    Only ids RTS nests count, so a piece of a number is not taken for a header."""
    out = [] if out is None else out
    pos = 0
    while pos + 6 <= len(body):
        pid, length = struct.unpack_from('<HI', body, pos)
        if pid not in NESTED or length < 6 or pos + length > len(body):
            pos += 1
            continue
        out.append((depth, pos, pid, body[pos + 6:pos + length]))
        nested(body[pos + 6:pos + length], depth + 1, out)
        pos += length
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('capture')
    ap.add_argument('--ids', help='comma-separated hex ids')
    ap.add_argument('--hex', action='store_true', help='print the bodies')
    ap.add_argument('--nested', action='store_true', help='list the nested packages')
    ap.add_argument('--counts', action='store_true')
    ap.add_argument('--limit', type=int, default=0, help='stop after this many frames shown')
    ap.add_argument('--conn', type=int, help='only this connection')
    ap.add_argument('--from', dest='t_from', type=float, help='from this time (s)')
    ap.add_argument('--to', dest='t_to', type=float, help='up to this time (s)')
    a = ap.parse_args()
    want = {int(x, 16) for x in a.ids.split(',')} if a.ids else None
    counts = {}
    shown = 0
    for t, kind, conn, data in frames(a.capture):
        if len(data) < 2:
            continue
        if a.conn is not None and conn != a.conn and not (kind == NOTE and conn == 0):
            continue
        if (a.t_from is not None and t < a.t_from) or (a.t_to is not None and t > a.t_to):
            continue
        if kind == NOTE:
            if not a.counts:
                print('%9.3f %-10s #%-8d %s' % (t, 'note', conn, data[6:].decode('utf-8', 'replace')))
            continue
        if kind in V2:
            mtype, pos = varint(data, 0)
            if mtype is None:
                continue
            if a.counts:
                key = ('v2 ' + V2_NAMES.get(mtype, str(mtype)), KINDS[kind])
                n, b = counts.get(key, (0, 0))
                counts[key] = (n + 1, b + len(data))
                continue
            if want:
                continue
            print('%9.3f %-10s #%-8d %s len %d' % (t, KINDS[kind], conn, V2_NAMES.get(mtype, 'type %d' % mtype), len(data) - pos))
            if a.hex:
                for i in range(pos, len(data), 32):
                    print('      %04x  %s' % (i - pos, data[i:i + 32].hex(' ')))
            shown += 1
            if a.limit and shown >= a.limit:
                break
            continue
        pid, = struct.unpack_from('<H', data)
        # the login reply carries no length field
        login_reply = kind == 1 and pid == 0x4600 and (len(data) < 6 or struct.unpack_from('<I', data, 2)[0] != len(data))
        body = data[2:] if login_reply else data[6:]
        if a.counts:
            key = (pid, KINDS.get(kind, kind))
            n, b = counts.get(key, (0, 0))
            counts[key] = (n + 1, b + len(data))
            continue
        if want and pid not in want:
            continue
        # the server's dump keeps no body of the logins and the voice: the
        # length field says how long it was
        cut = not login_reply and len(data) >= 6 and struct.unpack_from('<I', data, 2)[0] > len(data)
        shown_len = struct.unpack_from('<I', data, 2)[0] if cut else len(data)
        print('%9.3f %-10s #%-8d %04x len %d%s%s' % (t, KINDS.get(kind, kind), conn, pid, shown_len,
                                                    ' (login reply)' if login_reply else '', ' (body not kept)' if cut else ''))
        if a.hex:
            for i in range(0, len(body), 32):
                print('      %04x  %s' % (i, body[i:i + 32].hex(' ')))
        if a.nested:
            for depth, pos, npid, nbody in nested(body):
                print('      %s%04x at %d len %d' % ('  ' * depth, npid, pos, len(nbody) + 6))
        shown += 1
        if a.limit and shown >= a.limit:
            break
    if a.counts:
        for (pid, kind), (n, b) in sorted(counts.items(), key=lambda item: (str(item[0][0]), item[0][1])):
            name = pid if isinstance(pid, str) else '%04x' % pid
            print('%-22s %-10s x%-7d %d B' % (name, kind, n, b))


if __name__ == '__main__':
    main()
