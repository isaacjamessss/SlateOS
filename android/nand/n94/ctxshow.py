#!/usr/bin/env python3
"""ctxshow.py DIR -- decode ctxraw.bin (k93scan raw of ctxreq.bin): base list and type-7 SBs."""
import os, struct, sys, collections
d = sys.argv[1]; R = 8225
sbs = [int(x) for x in open(f'{d}/ctxlist.txt').read().split()]
raw = open(f'{d}/ctxraw.bin', 'rb').read()
def lba(p, slot):
    q = p[1:]; u = q[slot*4112:(slot+1)*4112]; return u[:1024] + u[1040:4112]
for k, sb in enumerate(sbs):
    pages = [raw[(k*4+bank)*R:(k*4+bank+1)*R] for bank in range(4)]
    base = lba(pages[0], 0)
    n = struct.unpack('<I', base[:4])[0]
    lst = list(struct.unpack(f'<{n}I', base[4:4+4*n])) if n < 33 else '?'
    arr = lba(pages[2], 0) + lba(pages[2], 1) + lba(pages[3], 0) + lba(pages[3], 1)   # VBAs 4..7
    types = collections.Counter(arr[8*i] for i in range(2048))
    t7 = [i for i in range(2048) if arr[8*i] == 7]
    print(f'ctx sb {sb}: base list {lst}; SB types {dict(types)}; type-7 {t7}')
