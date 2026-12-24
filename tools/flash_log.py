#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Reads a flash log: the zip F8 writes with flash_log=1 (gpu/shim/resogun_flash_log.h).

  flash_log.py FILE                 what stands out: pictures that differ from the ones around them,
                                    draws left out, images made, loaded or removed
  flash_log.py FILE N               picture N against the ones before and after it
  flash_log.py FILE N --list        every line of picture N
  flash_log.py FILE N --light       what the pass that lights the scene read, and what last wrote to it
  flash_log.py FILE N --sheet PNG   the small copies N-2 to N+2, side by side
Picture numbers count from 0 in the file."""
import argparse
import collections
import struct
import sys
import zipfile
import zlib

KINDS = ('draw indirect dispatch special DROPPED DROPPED-dispatch LATE image-made image-removed image-loaded '
         'image-copied image-cleared clear-made clear-dropped').split()
DRAW, INDIRECT, DISPATCH, SPECIAL, DROPPED, DROPPED_DISPATCH, LATE, MADE, REMOVED, LOADED, COPIED, CLEARED, *_ = range(14)
FLAGS = ('depth-cleared', 'color-cleared', 'waited', 'feedback', 'not-built')
WAITED = 4
ROLES = ('reads', 'color', 'depth', 'writes')
EVENT = struct.Struct('<4B2H10I')
FIELDS = 'kind flags reason images width height ps vs count instances ps_values vs_values depth_control mask blend mesh'
Event = collections.namedtuple('Event', FIELDS + ' used')


class Log:
    def __init__(self, path):
        with zipfile.ZipFile(path) as zf:
            text = {n: zf.read(n).decode('utf-8', 'replace') for n in ('read-me.txt', 'pictures.txt', 'image-table.txt', 'reasons.txt')}
            head = dict(line.split(' ', 1) for line in text['read-me.txt'].splitlines()[:5])
            if text['read-me.txt'].splitlines()[0] != 'flash log 1' or int(head['event-bytes']) != EVENT.size:
                raise SystemExit(f'{path}: a flash log of another version')
            self.about = head['about']
            self.width, self.height = map(int, head['small'].split())
            parts = sorted(n[7:9] for n in zf.namelist() if n.startswith('events-'))
            raw = {kind: b''.join(zf.read(f'{kind}-{p}.bin') for p in parts) for kind in ('events', 'images', 'small', 'values')}
        self.reasons = text['reasons.txt'].split('\n')
        self.table = {int(f[0]): f for f in (line.split() for line in text['image-table.txt'].splitlines()[1:])}
        self.rows = [line.split() for line in text['pictures.txt'].splitlines()[1:]]
        size = self.width * self.height * 3
        self.small = []
        for i in range(len(self.rows)): # the first of 60 is whole, the others are differences from the one before
            data = raw['small'][i * size:(i + 1) * size]
            self.small.append(bytes((a + b) & 255 for a, b in zip(data, self.small[-1])) if i % 60 else data)
        self.pictures, self.values = [], []
        at = image_at = value_at = 0
        for row in self.rows:
            events = []
            for _ in range(int(row[3])):
                fields = EVENT.unpack_from(raw['events'], at)
                at += EVENT.size
                used = struct.unpack_from(f'<{fields[3]}I', raw['images'], image_at * 4)
                image_at += fields[3]
                events.append(Event(*fields, tuple((u >> 28, u & 0xfffffff) for u in used)))
            self.pictures.append(events)
            self.values.append(raw['values'][value_at:value_at + int(row[5])])
            value_at += int(row[5])

    def image(self, number):
        f = self.table.get(number)
        return f'#{number}' + (f' {f[2]}x{f[3]}' + (f'x{f[4]}' if f[4] != '1' else '') + f' at {f[1]} format {f[6]}' if f else '')

    def describe(self, e):
        kind = KINDS[e.kind] if e.kind < len(KINDS) else str(e.kind)
        flags = ' '.join(n for i, n in enumerate(FLAGS) if e.flags >> i & 1)
        why = f' ({self.reasons[e.reason]})' if e.reason else ''
        if e.kind >= MADE:
            source = f' from #{e.vs}' if e.kind == COPIED else ''
            return f'{kind} {self.image(e.ps)}{source}'
        used = ''.join(f' {ROLES[r]} #{i}' for r, i in e.used)
        place = f' into {e.ps_values:x}00 depth {e.vs_values:x}00' if e.kind in (SPECIAL, DROPPED) else ''
        return f'{kind}{why} ps {e.ps:08x} vs {e.vs:08x} n {e.count}x{e.instances} {e.width}x{e.height}{place} {flags}{used}'

    def differs(self, n):
        """(places that differ, darker ones) of picture n, where the ones around it agree; 2x2 averages."""
        if not 0 < n < len(self.small) - 1:
            return 0, 0
        a, m, z = (self.small[i] for i in (n - 1, n, n + 1))
        hits = dark = 0
        w = self.width * 3
        for y in range(0, self.height - 1, 2):
            for x in range(0, w, 6):
                down = up = 0
                for c in range(3):
                    p = y * w + x + c
                    at = (p, p + 3, p + w, p + w + 3)
                    va, vm, vz = (sum(s[q] for q in at) / 4 for s in (a, m, z))
                    if abs(va - vz) > 3:
                        break
                    down, up = max(down, min(va, vz) - vm), max(up, vm - max(va, vz))
                else:
                    if max(down, up) >= 5:
                        hits += 1
                        dark += down > up
        return hits, dark


def what(e):
    """What makes two draws of different pictures the same one."""
    return (e.kind, e.ps, e.vs, e.count if e.kind != INDIRECT else 0, e.width, e.height, e.mask, e.blend, e.depth_control)


def overview(log):
    print(log.about)
    rows = log.rows
    print(f'{len(rows)} pictures, {rows[0][1]} to {rows[-1][1]}, longest gap {max(int(r[2]) for r in rows)} ms')
    found = [log.differs(n) for n in range(len(rows))]
    print('\nPictures that differ from both neighbours (places of 2040, darker):')
    for n in sorted(range(len(rows)), key=lambda n: -found[n][0])[:8]:
        if found[n][0]:
            print(f'  {n:3} {rows[n][1]}  {found[n][0]} ({found[n][1]} darker)')
    print('\nDraws left out, and images (pictures):')
    seen = collections.defaultdict(list)
    for n, events in enumerate(log.pictures):
        for e in events:
            if e.kind in (DROPPED, LATE) or (e.kind == DROPPED_DISPATCH and log.reasons[e.reason] == 'no pipeline'):
                seen[log.describe(e)].append(n)
            elif e.kind >= MADE:
                seen[KINDS[e.kind]].append(n)
    for text, at in sorted(seen.items(), key=lambda s: len(s[1])):
        picture = sorted(set(at))
        print(f'  {len(at):6} x {text}: ' + ' '.join(map(str, picture[:12])) + (' ...' if len(picture) > 12 else ''))
    odd = [(n, len(p)) for n, p in enumerate(log.pictures) if 0 < n < len(rows) - 1 and
           abs(len(p) - len(log.pictures[n - 1])) > 40 and abs(len(p) - len(log.pictures[n + 1])) > 40]
    print('\nPictures with many more or fewer lines than both neighbours:', ' '.join(f'{n}({c})' for n, c in odd[:20]) or 'none')


def compare(log, n):
    here, around = log.pictures[n], [log.pictures[i] for i in (n - 1, n + 1) if 0 <= i < len(log.pictures)]
    count = collections.Counter(map(what, here))
    others = [collections.Counter(map(what, p)) for p in around]
    print(f'picture {n} at {log.rows[n][1]}, {log.rows[n][2]} ms after the one before; differs in %d places, darker in %d' % log.differs(n))
    first = {what(e): e for p in (*around, here) for e in p}
    print('\nOnly here, or more often than in both neighbours:')
    for k in count:
        if all(count[k] > o[k] for o in others):
            print(f'  {count[k]} ({" ".join(str(o[k]) for o in others)}) {log.describe(first[k])}')
    print('\nMissing here, or less often than in both neighbours:')
    for k in set().union(*others):
        if all(count[k] < o[k] for o in others):
            print(f'  {count[k]} ({" ".join(str(o[k]) for o in others)}) {log.describe(first[k])}')
    if len(around) < 2:
        return
    print('\nSame draw, other images or flags than in both neighbours:')
    def nth(events):
        number, out = collections.Counter(), {}
        for e in events:
            if e.kind <= DISPATCH:
                out[what(e), number[what(e)]] = e
                number[what(e)] += 1
        return out
    a, m, z = nth(around[0]), nth(here), nth(around[1])
    shown = waited = 0
    for k in m.keys() & a.keys() & z.keys():
        other = a[k].flags ^ m[k].flags if a[k].flags == z[k].flags else 0
        waited += other == WAITED # where the waits fall changes with the order of the draws
        if a[k].used == z[k].used != m[k].used or other & ~WAITED:
            shown += 1
            if shown <= 40:
                print(f'  here   {log.describe(m[k])}\n  before {log.describe(a[k])}')
    print(f'  {shown} draws' if shown else '  none')
    print(f'  and {waited} draws differ only in whether they waited for earlier work')
    print('\nFed the values of the picture before (new ones came before and after):')
    before = nth(log.pictures[n - 2]) if n > 1 else {}
    old = [k for k in m.keys() & a.keys() & z.keys() & before.keys() for f in ('ps_values', 'vs_values')
           if getattr(m[k], f) == getattr(a[k], f) != getattr(before[k], f) and getattr(z[k], f) != getattr(m[k], f)]
    for k in old[:20]:
        print('  ' + log.describe(m[k]))
    print(f'  {len(old)} draws' if old else '  none')


def light(log, n):
    last = {}
    for number in range(n + 1):
        for i, e in enumerate(log.pictures[number]):
            if number == n and e.kind == DRAW and e.count <= 12 and any(
                    r == 0 and log.table.get(im, ['', '', '0', '', '1'])[4] != '1' and int(log.table[im][2]) >= 512 for r, im in e.used):
                print(f'line {i}: {log.describe(e)}')
                for role, im in e.used:
                    if role == 0:
                        print(f'  reads {log.image(im)}')
                        for when, text in last.get(im, [])[-3:]:
                            print(f'      written in picture {when}: {text[:150]}')
            written = [im for role, im in e.used if role] if e.kind <= DISPATCH else [e.ps] if e.kind >= MADE else []
            for im in written:
                last.setdefault(im, []).append((number, log.describe(e)))
                del last[im][:-3]


def sheet(log, n, path, scale=4, gap=6):
    pictures = [log.small[i] for i in range(n - 2, n + 3) if 0 <= i < len(log.small)]
    rows, w = [], log.width * 3
    for y in range(log.height):
        line = b'\0' + (b'\xff' * 3 * gap).join(
            b''.join(p[y * w + x:y * w + x + 3] * scale for x in range(0, w, 3)) for p in pictures)
        rows += [line] * scale
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    header = struct.pack('>IIBBBBB', (len(rows[0]) - 1) // 3, len(rows), 8, 2, 0, 0, 0)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b''))
    print(f'{path}: pictures {max(n - 2, 0)} to {min(n + 2, len(log.small) - 1)}')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('file')
    parser.add_argument('picture', nargs='?', type=int)
    parser.add_argument('--list', action='store_true')
    parser.add_argument('--light', action='store_true')
    parser.add_argument('--sheet', metavar='PNG')
    args = parser.parse_args()
    sys.stdout.reconfigure(errors='replace')
    log = Log(args.file)
    if args.picture is None:
        return overview(log)
    if not 0 <= args.picture < len(log.pictures):
        raise SystemExit(f'pictures 0 to {len(log.pictures) - 1}')
    if args.sheet:
        sheet(log, args.picture, args.sheet)
    elif args.light:
        light(log, args.picture)
    elif args.list:
        for i, e in enumerate(log.pictures[args.picture]):
            print(i, log.describe(e))
    else:
        compare(log, args.picture)


if __name__ == '__main__':
    main()
