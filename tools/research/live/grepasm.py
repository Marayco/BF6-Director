"""Exploration: disassemble every .pdata function in a range and print the lines matching a pattern (with the function start)."""
import sys, re, io
import asm
lo, hi, pat = int(sys.argv[1], 16), int(sys.argv[2], 16), re.compile(sys.argv[3])
for b, e in asm.pdata():
    if lo <= b < hi:
        lines = []
        asm.dis(b, e - b, maxins=5000, out=lines.append)
        for l in lines:
            if pat.search(l): print('fn 0x%X: %s' % (b, l.strip()))
