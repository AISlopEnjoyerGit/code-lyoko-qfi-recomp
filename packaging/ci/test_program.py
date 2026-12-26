"""A stand-in for the game's program, to try the whole chain on machines where the game may not be (GitHub's).

    python3 packaging/ci/test_program.py FOLDER       writes FOLDER/sys/main.dol and FOLDER/files/data

Everything here is written by hand: a DOL whose memory is laid out as the game's, filled with functions that only return. Its entry
does some arithmetic, prints nothing, and for a while draws a square with a colour in each corner over a dark blue
background. It ends with 0 if the arithmetic was right.
"""
import pathlib
import re
import struct
import sys

ENTRY = 0x8000403C
FIFO_DATA = 0x801EC060
XFB = 0x80900000
FRAMES = 2400
# where each part goes: place in the header, address, size
PARTS = [(0, 0x80004000, 0x24E0), (1, 0x80006A40, 0x1E5560), (7, 0x800064E0, 0x260), (8, 0x80006740, 0x300), (9, 0x801EBFA0, 0xA0), (10, 0x801EC040, 0x20),
         (11, 0x801EC060, 0xC200), (12, 0x801F8260, 0x336C0), (13, 0x8059F2C0, 0x980), (14, 0x805A0E20, 0x3800)]
# functions of the console's library that the runtime has its own of, by the address it keeps them under
KEYS = {'init': 0x801B94A4, 'next': 0x801BAAB8, 'black': 0x801BAB2C, 'flush': 0x801BA9A4,
        'source': 0x8016F438, 'size': 0x8016F4B8, 'copy': 0x8016FC38}


def addresses():
    """Where this game has them."""
    table = (pathlib.Path(__file__).resolve().parents[2] / 'runtime/include/guest_abi/guest_versions.inc').read_text('utf8')
    ranges = [(int(a, 16), int(b, 16), int(c, 16)) for a, b, c in re.findall(r'\(Lyoko, (\w+), (\w+), (-?0x\w+)\)', table)]
    return {name: next(key + move for first, last, move in ranges if first <= key <= last) for name, key in KEYS.items()}


VI = addresses()


def d_form(op, a, b, value):
    return op << 26 | a << 21 | b << 16 | value & 0xFFFF


def lis(r, v): return d_form(15, r, 0, v)
def li(r, v): return d_form(14, r, 0, v)
def addi(r, a, v): return d_form(14, r, a, v)
def ori(r, a, v): return d_form(24, a, r, v)
def mulli(r, a, v): return d_form(7, r, a, v)
def lwz(r, a, v): return d_form(32, r, a, v)
def stw(r, a, v): return d_form(36, r, a, v)
def stb(r, a, v): return d_form(38, r, a, v)
def lbzu(r, a, v): return d_form(35, r, a, v)
def lfs(f, a, v): return d_form(48, f, a, v)
def stfs(f, a, v): return d_form(52, f, a, v)
def cmpwi(a, v): return d_form(11, 0, a, v)
def fmuls(d, a, c): return 59 << 26 | d << 21 | a << 16 | c << 6 | 25 << 1
def fadds(d, a, b): return 59 << 26 | d << 21 | a << 16 | b << 11 | 21 << 1


MFLR_R0, MTLR_R0, BLR = 0x7C0802A6, 0x7C0803A6, 0x4E800020


def mtctr(r): return 31 << 26 | r << 21 | 9 << 16 | 467 << 1


class Code:
    def __init__(self, at):
        self.at, self.words, self.marks, self.jumps = at, [], {}, []

    def __call__(self, *words):
        self.words += words

    def mark(self, name):
        self.marks[name] = len(self.words)

    def jump(self, name, base):
        self.jumps.append((len(self.words), name))
        self.words.append(base)

    def call(self, address):
        self.words.append(18 << 26 | (address - self.at - 4 * len(self.words)) & 0x3FFFFFC | 1)

    def constant(self, r, value):
        self(lis(r, value >> 16), ori(r, r, value))

    def done(self):
        for place, name in self.jumps:
            self.words[place] |= (self.marks[name] - place) * 4 & 0xFFFC
        return struct.pack(f'>{len(self.words)}I', *self.words)


def f32(*values):
    return struct.pack(f'>{len(values)}f', *values)


def cp(register, value):
    return struct.pack('>BBI', 0x08, register, value)


def xf(address, data):
    return struct.pack('>BHH', 0x10, len(data) // 4 - 1, address) + data


def bp(register, value):
    return struct.pack('>BI', 0x61, register << 24 | value)


def picture():
    """What a frame sends to the graphics chip."""
    out = cp(0x50, 1 << 9 | 1 << 13) + cp(0x60, 0) + cp(0x70, 1 | 4 << 1 | 1 << 13 | 5 << 14 | 1 << 30) + cp(0x80, 0x80000000) + cp(0x90, 0)
    out += cp(0x30, 0) + cp(0x40, 0)
    out += xf(0x0000, f32(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0))
    out += xf(0x1008, struct.pack('>I', 1)) + xf(0x1009, struct.pack('>I', 1))
    out += xf(0x100A, struct.pack('>IIII', 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF)) + xf(0x100E, struct.pack('>IIII', 1, 1, 1, 1))
    out += xf(0x1018, struct.pack('>II', 0, 0)) + xf(0x101A, f32(320, -264, 16777215, 320 + 342, 264 + 342, 16777215))
    out += xf(0x1020, f32(1, 0, 1, 0, 1, 0) + struct.pack('>I', 1)) + xf(0x103F, struct.pack('>I', 0))
    out += bp(0x00, 0x10) + bp(0x20, 342 << 12 | 342) + bp(0x21, 342 + 639 << 12 | 342 + 527) + bp(0x59, 171 << 10 | 171)
    out += bp(0x28, 0) + bp(0xC0, 0x08FFFA) + bp(0xC1, 0x08FFD0)
    for k in range(4):
        out += bp(0xF6 + 2 * k, 0x4) + bp(0xF7 + 2 * k, 0xE)
    out += bp(0x40, 0) + bp(0x41, 0x18) + bp(0x42, 0) + bp(0x43, 0) + bp(0xF3, 0x3F0000)
    out += struct.pack('>BH', 0x80, 4)
    for x, y, colour in ((-0.5, 0.6, 0xFF3020FF), (0.5, 0.6, 0x30FF40FF), (0.5, -0.6, 0x3060FFFF), (-0.5, -0.6, 0xFFE030FF)):
        out += f32(x, y, -0.5) + struct.pack('>I', colour)
    out += bp(0x4F, 0xFF00 | 0x10) + bp(0x50, 0x30 << 8 | 0x60) + bp(0x51, 0xFFFFFF)
    return out + bytes(-len(out) % 32)


def program():
    fifo = picture()
    c = Code(ENTRY)
    c(MFLR_R0, stw(0, 1, 4), d_form(37, 1, 1, -32), stw(31, 1, 28), stw(30, 1, 24), stw(29, 1, 20))
    # 70 in r29: ten times 7, and half of 140 by floating point
    c(li(29, 0), li(5, 10), mtctr(5))
    c.mark('sum')
    c(addi(29, 29, 7))
    c.jump('sum', 0x42000000)  # bdnz
    c.constant(4, FIFO_DATA + 0x2000)
    c(lfs(1, 4, 0), lfs(2, 4, 4), fmuls(3, 1, 2), fadds(3, 3, 3), stfs(3, 4, 8), lwz(6, 4, 8))
    c(lwz(7, 4, 12), 0x7C063800)  # cmpw r6, r7
    c.jump('right', 0x41820000)  # beq
    c(li(29, -1))
    c.mark('right')
    c.call(VI['init'])
    c(li(3, 0), li(4, 0), li(5, 640), li(6, 528))
    c.call(VI['source'])
    c(li(3, 640), li(4, 528))
    c.call(VI['size'])
    c(li(30, FRAMES))
    c.mark('frame')
    c.constant(4, FIFO_DATA - 1)
    c.constant(6, 0xCC008000)
    c.constant(5, len(fifo))
    c(mtctr(5))
    c.mark('byte')
    c(lbzu(7, 4, 1), stb(7, 6, 0))
    c.jump('byte', 0x42000000)
    c.constant(3, XFB)
    c(li(4, 1))
    c.call(VI['copy'])
    c.constant(3, XFB)
    c.call(VI['next'])
    c(li(3, 0))
    c.call(VI['black'])
    c.call(VI['flush'])
    c(addi(30, 30, -1), cmpwi(30, 0))
    c.jump('frame', 0x40820000)  # bne
    c(addi(3, 29, 0), lwz(31, 1, 28), lwz(30, 1, 24), lwz(29, 1, 20), addi(1, 1, 32), lwz(0, 1, 4), MTLR_R0, BLR)
    return c.done(), fifo


def main():
    folder = pathlib.Path(sys.argv[1])
    code, fifo = program()
    memory = {}
    for place, address, size in PARTS:
        memory[address] = bytearray(struct.pack('>I', BLR) * (size // 4) if place < 7 else bytes(size))
    memory[0x80004000][ENTRY - 0x80004000:ENTRY - 0x80004000 + len(code)] = code
    data = memory[FIFO_DATA]
    data[:len(fifo)] = fifo
    data[0x2000:0x2010] = f32(5, 7, 0, 70)
    header, body = [0] * 64, b''
    for place, address, size in PARTS:
        header[place], header[18 + place], header[36 + place] = 0x100 + len(body), address, size
        body += bytes(memory[address])
    header[54:57] = [0x8022B940, 0x378CFC, ENTRY]
    (folder / 'sys').mkdir(parents=True, exist_ok=True)
    (folder / 'files/data').mkdir(parents=True, exist_ok=True)
    (folder / 'sys/main.dol').write_bytes(struct.pack('>64I', *header) + body)
    (folder / 'sys/boot.bin').write_bytes(b'RLKPFK' + bytes(0x43A))
    (folder / 'files/data/empty').write_bytes(b'')


main()
