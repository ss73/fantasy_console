#!/usr/bin/env python3
"""Generates rom/disasm.inc: WDC 65C02 opcode tables for the monitor.

  gen_disasm.py              write rom/disasm.inc
  gen_disasm.py --check CA65 also assemble every instruction with ca65 and
                             compare opcodes and sizes with the table

Each opcode has a mnemonic index and an addressing mode; the mode decides the
operand format and the instruction length."""
import os, subprocess, sys, tempfile

MODES = [  # name, length, format ('' = no operand; nn = byte, nnnn = word, rr = branch)
    ('imp', 1, ''), ('acc', 1, 'A'), ('imm', 2, '#$nn'), ('zp', 2, '$nn'), ('zpx', 2, '$nn,X'),
    ('zpy', 2, '$nn,Y'), ('abs', 3, '$nnnn'), ('absx', 3, '$nnnn,X'), ('absy', 3, '$nnnn,Y'),
    ('ind', 3, '($nnnn)'), ('indx', 2, '($nn,X)'), ('indy', 2, '($nn),Y'), ('izp', 2, '($nn)'),
    ('rel', 2, '$rr'), ('absxi', 3, '($nnnn,X)'), ('zprel', 3, '$nn,$rr'),
]
MODE = {m[0]: i for i, m in enumerate(MODES)}

OPS = {}
def op(code, mn, mode):
    OPS[code] = (mn, mode)

# ALU groups: ORA AND EOR ADC STA LDA CMP SBC
for base, mn in [(0x00, 'ORA'), (0x20, 'AND'), (0x40, 'EOR'), (0x60, 'ADC'), (0x80, 'STA'),
                 (0xA0, 'LDA'), (0xC0, 'CMP'), (0xE0, 'SBC')]:
    for off, mode in [(0x01, 'indx'), (0x05, 'zp'), (0x09, 'imm'), (0x0D, 'abs'), (0x11, 'indy'),
                      (0x12, 'izp'), (0x15, 'zpx'), (0x19, 'absy'), (0x1D, 'absx')]:
        if mn == 'STA' and mode == 'imm':
            continue
        op(base + off, mn, mode)
# shifts and inc/dec
for base, mn in [(0x00, 'ASL'), (0x20, 'ROL'), (0x40, 'LSR'), (0x60, 'ROR')]:
    op(base + 0x06, mn, 'zp'); op(base + 0x0A, mn, 'acc'); op(base + 0x0E, mn, 'abs')
    op(base + 0x16, mn, 'zpx'); op(base + 0x1E, mn, 'absx')
for base, mn in [(0xC0, 'DEC'), (0xE0, 'INC')]:
    op(base + 0x06, mn, 'zp'); op(base + 0x0E, mn, 'abs'); op(base + 0x16, mn, 'zpx'); op(base + 0x1E, mn, 'absx')
op(0x1A, 'INC', 'acc'); op(0x3A, 'DEC', 'acc')
# loads/stores/compares of X and Y
op(0xA2, 'LDX', 'imm'); op(0xA6, 'LDX', 'zp'); op(0xB6, 'LDX', 'zpy'); op(0xAE, 'LDX', 'abs'); op(0xBE, 'LDX', 'absy')
op(0xA0, 'LDY', 'imm'); op(0xA4, 'LDY', 'zp'); op(0xB4, 'LDY', 'zpx'); op(0xAC, 'LDY', 'abs'); op(0xBC, 'LDY', 'absx')
op(0x86, 'STX', 'zp'); op(0x96, 'STX', 'zpy'); op(0x8E, 'STX', 'abs')
op(0x84, 'STY', 'zp'); op(0x94, 'STY', 'zpx'); op(0x8C, 'STY', 'abs')
op(0x64, 'STZ', 'zp'); op(0x74, 'STZ', 'zpx'); op(0x9C, 'STZ', 'abs'); op(0x9E, 'STZ', 'absx')
op(0xE0, 'CPX', 'imm'); op(0xE4, 'CPX', 'zp'); op(0xEC, 'CPX', 'abs')
op(0xC0, 'CPY', 'imm'); op(0xC4, 'CPY', 'zp'); op(0xCC, 'CPY', 'abs')
op(0x89, 'BIT', 'imm'); op(0x24, 'BIT', 'zp'); op(0x34, 'BIT', 'zpx'); op(0x2C, 'BIT', 'abs'); op(0x3C, 'BIT', 'absx')
op(0x04, 'TSB', 'zp'); op(0x0C, 'TSB', 'abs'); op(0x14, 'TRB', 'zp'); op(0x1C, 'TRB', 'abs')
# branches and jumps
for code, mn in [(0x10, 'BPL'), (0x30, 'BMI'), (0x50, 'BVC'), (0x70, 'BVS'), (0x90, 'BCC'),
                 (0xB0, 'BCS'), (0xD0, 'BNE'), (0xF0, 'BEQ'), (0x80, 'BRA')]:
    op(code, mn, 'rel')
op(0x4C, 'JMP', 'abs'); op(0x6C, 'JMP', 'ind'); op(0x7C, 'JMP', 'absxi'); op(0x20, 'JSR', 'abs')
# implied
for code, mn in [(0x00, 'BRK'), (0x40, 'RTI'), (0x60, 'RTS'), (0x08, 'PHP'), (0x28, 'PLP'), (0x48, 'PHA'),
                 (0x68, 'PLA'), (0xDA, 'PHX'), (0xFA, 'PLX'), (0x5A, 'PHY'), (0x7A, 'PLY'), (0x18, 'CLC'),
                 (0x38, 'SEC'), (0x58, 'CLI'), (0x78, 'SEI'), (0xB8, 'CLV'), (0xD8, 'CLD'), (0xF8, 'SED'),
                 (0xAA, 'TAX'), (0xA8, 'TAY'), (0x8A, 'TXA'), (0x98, 'TYA'), (0xBA, 'TSX'), (0x9A, 'TXS'),
                 (0xE8, 'INX'), (0xCA, 'DEX'), (0xC8, 'INY'), (0x88, 'DEY'), (0xEA, 'NOP'), (0xCB, 'WAI'),
                 (0xDB, 'STP')]:
    op(code, mn, 'imp')
# Rockwell bit instructions
for b in range(8):
    op(0x07 + b * 16, f'RMB{b}', 'zp'); op(0x87 + b * 16, f'SMB{b}', 'zp')
    op(0x0F + b * 16, f'BBR{b}', 'zprel'); op(0x8F + b * 16, f'BBS{b}', 'zprel')
# undefined opcodes: NOPs of fixed size on the WDC 65C02 (shown as '???')
for code in range(256):
    if code in OPS:
        continue
    lo = code & 0x0F
    if code in (0x02, 0x22, 0x42, 0x62, 0x82, 0xC2, 0xE2): OPS[code] = ('???', 'imm')
    elif code == 0x44: OPS[code] = ('???', 'zp')
    elif code in (0x54, 0xD4, 0xF4): OPS[code] = ('???', 'zpx')
    elif code in (0x5C, 0xDC, 0xFC): OPS[code] = ('???', 'abs')
    elif lo in (0x03, 0x0B): OPS[code] = ('???', 'imp')
    else: raise SystemExit(f'unhandled opcode {code:02X}')

def operand(mode):
    """A sample operand in ca65 syntax; branches go to themselves."""
    fmt = MODES[MODE[mode]][2]
    return fmt.replace('nnnn', '1234').replace('nn', '12').replace('$rr', '*')

def check(ca65):
    ld65 = os.path.join(os.path.dirname(ca65), 'ld65')
    with tempfile.TemporaryDirectory() as d:
        src = ['.setcpu "W65C02"', '.org $1000']
        order = []
        for code in range(256):
            mn, mode = OPS[code]
            if mn == '???':
                continue
            src.append(f'    {mn} {operand(mode)}'.rstrip())
            order.append(code)
        open(f'{d}/t.s', 'w').write('\n'.join(src) + '\n')
        subprocess.run([ca65, '-o', f'{d}/t.o', f'{d}/t.s'], check=True)
        subprocess.run([ld65, '-t', 'none', '-o', f'{d}/t.bin', f'{d}/t.o'], check=True)
        data = open(f'{d}/t.bin', 'rb').read()
    pos, bad = 0, 0
    for code in order:
        size = MODES[MODE[OPS[code][1]]][1]
        if data[pos] != code:
            print(f'mismatch: table {code:02X} {OPS[code]} assembled as {data[pos]:02X}'); bad += 1
        pos += size
    if pos != len(data):
        print(f'size mismatch: table {pos} bytes, ca65 {len(data)}'); bad += 1
    print(f'checked {len(order)} instructions against ca65: {"OK" if not bad else f"{bad} problems"}')
    return bad == 0

def base(mn):
    """RMB0..BBS7 share a 3-letter name; the monitor appends the bit number."""
    return mn[:3]

def write():
    names = sorted({base(mn) for mn, _ in OPS.values()})
    assert len(names) * 3 <= 256, 'mnemonic table must be indexable with one byte'
    out = ['; Generated by gen_disasm.py (do not edit): WDC 65C02 opcode tables.', '']
    out.append('; addressing modes: ' + ', '.join(f'{i} {m[0]}' for i, m in enumerate(MODES)))
    for i, m in enumerate(MODES):
        out.append(f'AM_{m[0].upper()} = {i}')
    out.append('am_length:')
    out.append('        .byte ' + ', '.join(str(m[1]) for m in MODES))
    out.append('; 3 characters each; RMB, SMB, BBR and BBS take the bit number from')
    out.append('; bits 4-6 of the opcode (low nibble 7 or F)')
    out.append('mnemonics:')
    for i in range(0, len(names), 8):
        out.append('        .byte ' + ', '.join(f'"{n}"' for n in names[i:i + 8]))
    out.append('op_mnemonic:            ; index * 3 into mnemonics')
    for i in range(0, 256, 16):
        out.append('        .byte ' + ', '.join(str(names.index(base(OPS[c][0])) * 3) for c in range(i, i + 16)))
    out.append('op_mode:')
    for i in range(0, 256, 16):
        out.append('        .byte ' + ', '.join(str(MODE[OPS[c][1]]) for c in range(i, i + 16)))
    here = os.path.dirname(os.path.abspath(__file__))
    open(os.path.join(here, 'disasm.inc'), 'w').write('\n'.join(out) + '\n')

    # The same tables for the C disassembler in the desktop debugger.
    c = ['/* Generated by rom/gen_disasm.py (do not edit): WDC 65C02 opcode tables. */',
         '#ifndef DISASM_TABLES_H', '#define DISASM_TABLES_H', '',
         f'enum {{ {", ".join("AM_" + m[0].upper() for m in MODES)} }};', '',
         'static const unsigned char am_length[] = { ' + ', '.join(str(m[1]) for m in MODES) + ' };',
         '/* operand format: nn = byte, nnnn = word, rr = branch target */',
         'static const char *const am_format[] = { ' + ', '.join(f'"{m[2]}"' for m in MODES) + ' };',
         'static const char *const op_name[256] = {']
    for i in range(0, 256, 8):
        c.append('    ' + ' '.join(f'"{OPS[j][0]}",' for j in range(i, i + 8)))
    c.append('};')
    c.append('static const unsigned char op_mode[256] = {')
    for i in range(0, 256, 16):
        c.append('    ' + ' '.join(f'{MODE[OPS[j][1]]},' for j in range(i, i + 16)))
    c += ['};', '', '#endif', '']
    open(os.path.join(here, '..', 'src', 'emu', 'disasm_tables.h'), 'w').write('\n'.join(c))

if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--check':
        sys.exit(0 if check(sys.argv[2]) else 1)
    write()
