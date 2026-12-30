#!/usr/bin/env python3
"""Converter of relocatable .elf applications of M-OS to MEZ format, see src/mez.h

Usage: elf2mez.py [app.elf] [app]  - convert (it may be the same file)
       elf2mez.py [app] ...        - show info about .mez files
"""
import os
import struct
import sys

HEADER = struct.Struct('<I4B4I5I')
MAGIC = 0x315A454D
SECTOR = 4096
FNS = ('__required_m_api_verion', '_init', 'main', '_fini', 'signal')

SHT_SYMTAB, SHT_RELA, SHT_NOBITS, SHT_REL, SHT_ARM_ATTRIBUTES = 2, 4, 8, 9, 0x70000003
SHF_WRITE, SHF_ALLOC = 1, 2
SHN_LORESERVE = 0xFF00
R_ARM_ABS32, R_ARM_THM_CALL = 2, 10


class Error(Exception):
    pass


class Section:
    def __init__(self, num, fields):
        self.num = num
        (self.name, self.type, self.flags, self.addr, self.offset, self.size,
         self.link, self.info, self.align, self.entsize) = fields
        self.align = self.align or 1
        self.rels = []  # offset, type, symbol
        self.pos = None  # in text or ram


def align_up(value, align):
    return (value + align - 1) & ~(align - 1)


def cpu_arch(data):
    """Tag_CPU_arch of .ARM.attributes, 0 - not specified"""
    i = 16
    while i + 1 < len(data):
        tag = data[i]
        i += 1
        if tag in (4, 5):  # Tag_CPU_raw_name, Tag_CPU_name
            i = data.index(0, i) + 1
        else:
            return data[i] if tag == 6 else 0
    return 0


def link_thm_call(image, pos, target):
    """BL, pos and target are offsets in the same segment"""
    i0, i1 = struct.unpack_from('<HH', image, pos)
    if i0 & 0xF800 != 0xF000 or i1 & 0xD000 != 0xD000:
        raise Error('unexpected instruction instead of BL: %04X %04X' % (i0, i1))
    s = i0 >> 10 & 1
    offset = -(s << 24) | (i1 >> 13 & 1 ^ s ^ 1) << 23 | (i1 >> 11 & 1 ^ s ^ 1) << 22 | (i0 & 0x3FF) << 12 | (i1 & 0x7FF) << 1
    offset += target - pos
    if not -(1 << 24) <= offset < 1 << 24:
        raise Error('too far BL')
    s = 1 if offset < 0 else 0
    struct.pack_into('<HH', image, pos, 0xF000 | s << 10 | offset >> 12 & 0x3FF,
                     0xD000 | (offset >> 23 & 1 ^ s ^ 1) << 13 | (offset >> 22 & 1 ^ s ^ 1) << 11 | offset >> 1 & 0x7FF)


def convert(elf):
    if len(elf) < 52 or elf[:7] != b'\x7fELF\x01\x01\x01':
        raise Error('it is not a 32-bit little endian ELF file')
    e_type, machine = struct.unpack_from('<HH', elf, 16)
    sh_offset, flags = struct.unpack_from('<II', elf, 32)
    sh_entsize, sh_num = struct.unpack_from('<HH', elf, 46)
    if machine != 40 or e_type != 1 or sh_entsize != 40:
        raise Error('it is not a relocatable ARM file (link it with -r)')
    if flags & 0x400:
        raise Error('hard float ABI is not supported')
    sections = [Section(i, struct.unpack_from('<10I', elf, sh_offset + i * 40)) for i in range(sh_num)]

    def content(s):
        data = elf[s.offset:s.offset + s.size]
        if len(data) != s.size:
            raise Error('unexpected end of file')
        return data

    def name_of(num):
        end = strtab.index(0, num)
        return strtab[num:end].decode('latin-1')

    cpu = 0
    symbols = None
    for s in sections:
        if s.type == SHT_SYMTAB:
            symbols = list(struct.iter_unpack('<IIIBBH', content(s)))  # name, value, size, info, other, shndx
            strtab = content(sections[s.link])
        elif s.type == SHT_ARM_ATTRIBUTES:
            cpu = cpu_arch(content(s))
    if not symbols:
        raise Error('there is no .symtab section')
    for s in sections:
        if s.type == SHT_REL:
            sections[s.info].rels += [(o, i & 0xFF, symbols[i >> 8]) for o, i in struct.iter_unpack('<II', content(s))]
        elif s.type == SHT_RELA and sections[s.info].flags & SHF_ALLOC:
            raise Error('RELA sections are not supported')

    fns = {}
    for sym in symbols:
        if sym[3] == 0x12 and sym[5] < SHN_LORESERVE and sym[5]:  # global function
            name = name_of(sym[0])
            if name in FNS:
                fns[name] = sym
    if 'main' not in fns:
        raise Error("'main' global function is not found")

    # only the sections used by the functions above
    used = []

    def use(num):
        s = sections[num]
        if s not in used:
            if not s.flags & SHF_ALLOC or s.align > SECTOR or s.align & s.align - 1:
                raise Error('unsupported section #%d' % num)
            used.append(s)

    for sym in fns.values():
        use(sym[5])
    for s in used:  # it grows
        for offset, kind, sym in s.rels:
            if not 0 < sym[5] < SHN_LORESERVE:
                raise Error("undefined symbol: '%s'" % name_of(sym[0]))
            use(sym[5])
    used.sort(key=lambda x: x.num)

    # bigger alignments first: less of gaps between the sections
    text = sorted((s for s in used if not s.flags & SHF_WRITE), key=lambda x: -x.align)
    data = sorted((s for s in used if s.flags & SHF_WRITE and s.type != SHT_NOBITS), key=lambda x: -x.align)
    bss = sorted((s for s in used if s.flags & SHF_WRITE and s.type == SHT_NOBITS), key=lambda x: -x.align)

    def place(group, pos):
        for s in group:
            s.pos = align_up(pos, s.align)
            pos = s.pos + s.size
        return pos

    def is_bad(s):  # a word on the bound of sectors of the flash
        return any(k == R_ARM_ABS32 and (s.pos + o) % SECTOR > SECTOR - 4 for o, k, _ in s.rels)

    pos = 0
    for s in text:
        s.pos = align_up(pos, s.align)
        while is_bad(s):
            s.pos += s.align
            if s.pos - pos > SECTOR:
                raise Error('not aligned relocations in section #%d' % s.num)
        pos = s.pos + s.size
    text_size = align_up(pos, 4)
    data_size = place(data, 0)
    ram_size = place(bss, data_size)

    image = bytearray(text_size + data_size)
    for s in text + data:
        s.base = s.pos + (text_size if s.flags & SHF_WRITE else 0)
        if s.type != SHT_NOBITS:
            image[s.base:s.base + s.size] = content(s)

    rels = []
    for s in text + data:
        for offset, kind, sym in s.rels:
            target = sections[sym[5]]
            in_ram = 1 if target.flags & SHF_WRITE else 0
            value = target.pos + sym[1]
            if offset + 4 > s.size:
                raise Error('wrong relocation in section #%d' % s.num)
            if kind == R_ARM_ABS32:
                value += struct.unpack_from('<I', image, s.base + offset)[0]
                struct.pack_into('<I', image, s.base + offset, value & 0xFFFFFFFF)
                rels.append((s.base + offset, in_ram))
            elif kind == R_ARM_THM_CALL and in_ram == (1 if s.flags & SHF_WRITE else 0):
                link_thm_call(image, s.pos + offset if not in_ram else s.base + offset,
                              value if not in_ram else value + text_size)
            else:
                raise Error('unsupported relocation type %d in section #%d' % (kind, s.num))
    if any(s.rels for s in bss):
        raise Error('relocations in .bss')
    rels.sort()
    packed = bytearray()
    prev = 0
    for offset, in_ram in rels:
        v = (offset - prev) << 1 | in_ram
        prev = offset
        while v > 0x7F:
            packed.append(v & 0x7F | 0x80)
            v >>= 7
        packed.append(v)

    entries = []
    for name in FNS:
        sym = fns.get(name)
        if sym and sections[sym[5]].flags & SHF_WRITE:
            raise Error("'%s' is placed in a writable section" % name)
        entries.append(sections[sym[5]].pos + sym[1] | 1 if sym else 0)
    log2 = [max([s.align for s in group] + [4]).bit_length() - 1 for group in (text, data + bss)]
    return HEADER.pack(MAGIC, cpu, log2[0], log2[1], 0, len(packed), text_size, data_size, ram_size - data_size,
                       *entries) + packed + image


def info(name):
    with open(name, 'rb') as f:
        data = f.read()
    if len(data) < HEADER.size or data[:4] != b'MEZ1':
        raise Error('it is not a MEZ file')
    _, cpu, _, _, _, rels, text, ram, bss, *entries = HEADER.unpack_from(data)
    print('%s: cpu %d, relocations %d, text %d, data %d, bss %d, functions: %s' % (
        name, cpu, rels, text, ram, bss, ', '.join('%s %Xh' % (n, e & ~1) for n, e in zip(FNS, entries) if e)))


def main(args):
    if not args:
        print(__doc__.strip())
        return 1
    try:
        if len(args) != 2 or open(args[0], 'rb').read(4) == b'MEZ1':
            for name in args:
                info(name)
            return 0
        with open(args[0], 'rb') as f:
            mez = convert(f.read())
        tmp = args[1] + '.tmp'
        with open(tmp, 'wb') as f:
            f.write(mez)
        os.replace(tmp, args[1])
    except (Error, OSError, ValueError, IndexError, struct.error) as e:
        print('elf2mez: %s: %s' % (args[0], e), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
