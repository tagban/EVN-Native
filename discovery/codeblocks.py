# The image's code, for every discovery script. A plain build has one code section (.text); a
# petool-built exe (EV Nova Community Edition) adds its patches' code as a second one (.p_text, at
# 0x871000, far past the original's data). The scripts came from a pipeline that assumed one .text,
# so they ask a Code object instead: it answers contains() / getStart() / getEnd() / getSize() like
# a memory block, over every initialized executable block, and never over the data between them.
#
# Plain data, no state across scripts: imported by the Jython post-scripts.
from ghidra.program.model.address import AddressSet


class Code(object):
    def __init__(self, prog):
        mem = prog.getMemory()
        self.blocks = sorted([b for b in mem.getBlocks() if b.isExecute() and b.isInitialized()],
                             key=lambda b: b.getStart().getOffset())
        if not self.blocks:
            raise Exception('no initialized executable memory blocks')
        self.set = AddressSet()
        for b in self.blocks:
            self.set.add(b.getStart(), b.getEnd())
        # inclusive [lo, hi] offsets, for the scripts that work on plain integers
        self.ranges = [(b.getStart().getOffset(), b.getEnd().getOffset()) for b in self.blocks]

    def contains(self, a):
        """a: an Address"""
        return self.set.contains(a)

    def has(self, off):
        """off: an integer offset"""
        for lo, hi in self.ranges:
            if lo <= off <= hi:
                return True
        return False

    def getStart(self):
        return self.blocks[0].getStart()

    def getEnd(self):
        return self.blocks[-1].getEnd()

    def getSize(self):
        return sum(b.getSize() for b in self.blocks)

    def names(self):
        return ', '.join(b.getName() for b in self.blocks)


def data_blocks(prog):
    """the initialized blocks that may hold pointers into code (not code, headers or resources)"""
    out = []
    for b in prog.getMemory().getBlocks():
        if b.isExecute() or not b.isInitialized():
            continue
        if b.getName() in ('Headers', '.rsrc', '.reloc'):
            continue
        out.append(b)
    return out
