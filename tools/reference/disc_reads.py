#!/usr/bin/env python3
"""List which disc files a run read, and when.

    disc_reads.py DISC reads.tsv [--frames-per-row N] [--compare OTHER.tsv | --tdort tdort.log]

DISC is the disc image (.iso with 2048-byte sectors, or a raw .bin with
2352-byte sectors). reads.tsv comes from `ref_runner --reads` (frame, byte
offset in the image, length). Each read is mapped to the file it falls in by
walking the disc's 3DO (Opera) file system, and the reads are grouped into
spans: a file read over a run of frames.

--tdort takes a converted game's tdort.log made with TDORT_LOG_READS=1 and
lists, per file, the frames each side first and last read it and how many
bytes, then the files only one side read. That shows a film or sound stream
the console plays and the converted game skips (or the other way round).
"""
import argparse
import re
import struct
import sys
from collections import defaultdict


class Disc:
    def __init__(self, path):
        self.f = open(path, 'rb')
        self.f.seek(0, 2)
        size = self.f.tell()
        self.raw = size % 2352 == 0 and size % 2048 != 0 or self._looks_raw()
        self.sector = 2352 if self.raw else 2048
        self.data_off = 16 if self.raw else 0
        self.files = []          # (first block, block count, path)
        hdr = self.block(0)
        if hdr[1:6] != b'ZZZZZ':
            sys.exit('not a 3DO disc (no volume header)')
        self.bsize = struct.unpack('>I', hdr[0x4C:0x50])[0]
        root_blocks = struct.unpack('>I', hdr[0x58:0x5C])[0]
        nav = struct.unpack('>I', hdr[0x60:0x64])[0]
        avatars = [struct.unpack('>I', hdr[0x64 + 4 * i:0x68 + 4 * i])[0] for i in range(nav + 1)]
        self._walk(avatars[0], root_blocks, '')

    def _looks_raw(self):
        self.f.seek(0)
        return self.f.read(12) == b'\x00' + b'\xff' * 10 + b'\x00'

    def block(self, n):
        self.f.seek(n * self.sector + self.data_off)
        return self.f.read(2048)

    def _walk(self, first, nblocks, prefix):
        for b in range(nblocks):
            blk = self.block(first + b)
            _next, _prev, _flags, end, start = struct.unpack('>iiIII', blk[:20])
            off = start
            while off < min(end, 2048) and off + 72 <= 2048:
                flags, _id, typ, bsize, nbytes, nblk = struct.unpack('>IIIIII', blk[off:off + 24])
                name = blk[off + 32:off + 64].split(b'\0')[0].decode('latin1')
                nav = struct.unpack('>I', blk[off + 64:off + 68])[0]
                av = struct.unpack('>I', blk[off + 68:off + 72])[0]
                path = prefix + '/' + name
                if flags & 0xFF == 7:
                    self._walk(av, nblk, path)
                else:
                    self.files.append((av, max(nblk, 1), path))
                off += 72 + 4 * nav
                if flags & 0xC0000000:
                    break
        self.files.sort()

    def file_at(self, block):
        lo, hi = 0, len(self.files) - 1
        while lo <= hi:
            mid = (lo + hi) // 2
            a, n, p = self.files[mid]
            if block < a: hi = mid - 1
            elif block >= a + n: lo = mid + 1
            else: return p, block - a
        return None, 0


def console_reads(disc, path):
    out = []                     # (frame, file, block in file, bytes)
    for line in open(path):
        fr, off, n = line.split('\t')
        fr, off, n = int(fr), int(off), int(n)
        blk = off // disc.sector
        f, rel = disc.file_at(blk)
        out.append((fr, f or '(system area)', rel, n))
    return out


def tdort_reads(path):
    pat = re.compile(r'read (\S.*?) block (\d+), (\d+) bytes .*frame (\d+)')
    out = []
    for line in open(path, errors='replace'):
        m = pat.search(line)
        if m:
            out.append((int(m.group(4)), '/' + m.group(1).lstrip('$/').replace('$boot/', ''), int(m.group(2)), int(m.group(3))))
    return out


def summary(reads):
    s = defaultdict(lambda: [None, None, 0])
    for fr, f, _b, n in reads:
        e = s[f.lower()]
        e[0] = fr if e[0] is None else min(e[0], fr)
        e[1] = fr if e[1] is None else max(e[1], fr)
        e[2] += n
    return s


def spans(reads, gap):
    out = []
    for fr, f, _b, n in reads:
        if out and out[-1][2] == f and fr - out[-1][1] <= gap:
            out[-1][1] = fr; out[-1][3] += n
        else:
            out.append([fr, fr, f, n])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('disc'); ap.add_argument('reads')
    ap.add_argument('--tdort', help="converted game's tdort.log (TDORT_LOG_READS=1)")
    ap.add_argument('--gap', type=int, default=120, help='frames between reads that still join one span')
    a = ap.parse_args()
    d = Disc(a.disc)
    con = console_reads(d, a.reads)
    if not a.tdort:
        for f0, f1, f, n in spans(con, a.gap):
            print('%6d-%6d  %9d bytes  %s' % (f0, f1, n, f))
        return
    pc = tdort_reads(a.tdort)
    sc, sp = summary(con), summary(pc)
    print('%-44s %21s %21s' % ('file', 'console frames / KB', 'converted frames / KB'))
    for f in sorted(set(sc) | set(sp), key=lambda k: (sc.get(k, sp.get(k))[0])):
        c, p = sc.get(f), sp.get(f)
        cs = '%6d-%-6d %6d' % (c[0], c[1], c[2] // 1024) if c else '%21s' % '-'
        ps = '%6d-%-6d %6d' % (p[0], p[1], p[2] // 1024) if p else '%21s' % '-'
        flag = '' if c and p else '   <-- console only' if c else '   <-- converted only'
        print('%-44s %s %s%s' % (f[-44:], cs, ps, flag))


if __name__ == '__main__':
    main()
