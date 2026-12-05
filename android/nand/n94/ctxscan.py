#!/usr/bin/env python3
"""ctxscan.py META.bin -- list context superblocks (first record type 0x1f, flag 1) from a k93scan
meta dump; writes ctxreq.bin (raw requests: VBAs 0..7 of each) next to META."""
import os, struct, sys
B, P = 2064, 256
b = open(sys.argv[1], 'rb').read()
ctx = []
for i in range(len(b) // 24):
    r = b[i*24:i*24+24]
    die, st, blk, pg = r[0], r[1], r[2] | r[3] << 8, r[4]
    if die == 0 and pg == 0 and st == 0x40 and r[8] == 0x1f and r[9] == 1:
        ctx.append((int.from_bytes(r[10:16], 'little'), blk))
ctx.sort()
print('contexts (weave, sb):', [(hex(w), s) for w, s in ctx])
req = []
for w, sb in ctx:
    for bank in range(4):                       # page 0 of each bank: VBAs 0..7
        req.append((bank * B + sb) * P)
open(os.path.join(os.path.dirname(sys.argv[1]), 'ctxreq.bin'), 'wb').write(b''.join(struct.pack('<I', x) for x in req))
open(os.path.join(os.path.dirname(sys.argv[1]), 'ctxlist.txt'), 'w').write('\n'.join(str(s) for w, s in ctx))
