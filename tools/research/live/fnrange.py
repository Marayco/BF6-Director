import sys
import asm
lo, hi = int(sys.argv[1], 16), int(sys.argv[2], 16)
for b, e in asm.pdata():
    if lo <= b < hi: print('  0x%X  size 0x%X' % (b, e - b))
