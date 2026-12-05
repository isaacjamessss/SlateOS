#!/usr/bin/env python3
"""n94dump.py -- raw-dump the iPhone 4S's written NAND pages into the offline
harness layout (devices/a5/tools/nand-offline), as sparse files.

  n94dump.py list META_ALL.bin LIST.bin      positions to read (u32 each)
  n94dump.py recv LIST.bin OUTDIR < stream   k93scan raw's output -> files

Layout (N94): bus{b}-cau{c}.b{S}.bin for S in 0,500,...,2000; page p of block B
at ((B - S) * 256 + p) * 8224; a .st sidecar, one status byte a page, 0x49
(erased) where nothing was read.  die = bus | cau << 1.
"""
import os, struct, sys
BLOCKS, PAGES, RAW = 2064, 256, 8224
SEGS = [0, 500, 1000, 1500, 2000]

def seg(blk):
    s = max(x for x in SEGS if x <= blk)
    return s, SEGS.index(s)

def cmd_list(meta, out):
    b = open(meta, 'rb').read()
    want = set()
    for i in range(len(b) // 24):
        r = b[i * 24:i * 24 + 24]
        die, st, blk, pg = r[0], r[1], r[2] | r[3] << 8, r[4]
        if st != 0x49:
            want.add((die * BLOCKS + blk) * PAGES + pg)
    for die in range(4):                     # the top blocks: SLC data sits past MLC gaps
        for blk in range(2048, BLOCKS):
            for pg in range(PAGES):
                want.add((die * BLOCKS + blk) * PAGES + pg)
    w = sorted(want)
    open(out, 'wb').write(b''.join(struct.pack('<I', x) for x in w))
    print(f'{len(w)} pages, {len(w) * RAW / 2**30:.2f} GiB')

def cmd_recv(lst, outdir):
    os.makedirs(outdir, exist_ok=True)
    w = struct.unpack(f'<{os.path.getsize(lst) // 4}I', open(lst, 'rb').read())
    fd, sfd = {}, {}
    for b in range(2):
        for c in range(2):
            for s in SEGS:
                nb = min(500, BLOCKS - s)
                p = f'{outdir}/bus{b}-cau{c}.b{s}.bin'
                f = open(p, 'r+b' if os.path.exists(p) else 'w+b')
                f.truncate(nb * PAGES * RAW)                # sparse
                fd[(b, c, s)] = f
                sp = p + '.st'
                if not os.path.exists(sp):
                    open(sp, 'wb').write(b'\x49' * (nb * PAGES))
                sfd[(b, c, s)] = open(sp, 'r+b')
    inp = sys.stdin.buffer
    n = 0
    for where in w:
        rec = inp.read(1 + RAW)
        if len(rec) != 1 + RAW:
            print(f'stream ended after {n} of {len(w)} pages'); break
        die, blk, pg = where // (BLOCKS * PAGES), where // PAGES % BLOCKS, where % PAGES
        s, _ = seg(blk); key = (die & 1, die >> 1, s)
        off = (blk - s) * PAGES + pg
        if rec[0] != 0x49:
            fd[key].seek(off * RAW); fd[key].write(rec[1:])
        sfd[key].seek(off); sfd[key].write(rec[:1])
        n += 1
        if n % 20000 == 0:
            print(f'{n}/{len(w)}', flush=True)
    for f in list(fd.values()) + list(sfd.values()):
        f.close()
    print(f'done: {n} pages')

if __name__ == '__main__':
    {'list': cmd_list, 'recv': cmd_recv}[sys.argv[1]](*sys.argv[2:])
