import sys
from lv import *
a = int(sys.argv[1], 16); n = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x100
print('0x%X %s' % (a, what(a)))
dump(a, n)
