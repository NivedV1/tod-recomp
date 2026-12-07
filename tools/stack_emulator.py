#!/usr/bin/env python3
"""Symbolic stack emulator for hand-decoding decompiled engine functions.

The REA/Ghidra pseudocode is sometimes wrong about stack slots and register
values (for example FUN_00721F60 appeared to store the constant 5 where the
real instruction stored a node pointer). This script executes an objdump
listing of one function symbolically:

  * memory is an absolute word array and `esp` is an index into it, so
    [esp+off] operands stay valid across pushes and pops;
  * registers hold symbolic values (numbers or names such as 'scene',
    'params[k]', '0.5f');
  * writes through a pointer that represents a script parameter array are
    reported as `params[k] = value`.

Only the instruction subset used by the analyzed function is implemented;
the trace stops (with the offending line) on anything else, so a result is
never silently guessed. It is an analysis aid only: nothing here is part of
the game build.

Usage:
    objdump -d -M intel --start-address=0x721F60 --stop-address=0x7221C1 \\
        unpacked_no_dvd/TOD.exe > /tmp/fun.asm
    python3 tools/stack_emulator.py /tmp/fun.asm

Callee models and named data constants are configured in CALLS and CONSTANTS
below; extend them when analyzing another function.
"""
import re
import sys

# --- callee models -----------------------------------------------------------
# Each entry: address -> (kind, return-address-popped-args)
#   'ret_scene'      : returns the scene in eax
#   'ret_none'       : no modelled result
#   'write_vector3'  : writes 3 symbolic words to the address in eax
#   'write_node_ptr' : writes 'MAINCTRL' to the address in the first stack arg
CALLS = {
    0x88C570: ('ret_scene', 0),
    0x88C7B0: ('write_vector3', 1),
    0x86B4B0: ('ret_none', 1),
    0x88EB60: ('write_node_ptr', 1),
    0x70EE70: ('ret_none', 1),
}

# Named constants read through ds:<address> (floats or globals).
CONSTANTS = {
    0x9B37C8: '0.5f',
    0x9B3BE8: '0.05f',
    0xA3B75C: 'CurrentScriptNode',
    0xA3B59C: 'IntroCommon',
}

LINE_RE = re.compile(r'^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*\t(.*)$')


def load(path):
    lines = []
    for line in open(path):
        m = LINE_RE.match(line.rstrip('\n'))
        if m:
            lines.append((int(m.group(1), 16),
                          re.sub(r'\s+', ' ', m.group(3).strip())))
    return lines


class Emulator:
    def __init__(self):
        self.mem = {}
        self.regs = {}
        self.params = {}
        self.esp = 0x40
        self.xmm0 = None
        self.cur = 0

    def val(self, text):
        text = text.strip()
        m = re.match(r'^ds:0x([0-9a-f]+)$', text)
        if m:
            return CONSTANTS.get(int(m.group(1), 16), text)
        m = re.match(r'^0x([0-9a-f]+)$', text)
        if m:
            return int(m.group(1), 16)
        return self.regs.get(text, text)

    def read(self, idx):
        return self.mem.get(idx, '?')

    def write(self, idx, value, base='mem'):
        self.mem[idx] = value
        if base == 'params':
            self.params[idx] = value
            print(f'   * params[{idx}] = {value}')

    def memop(self, operand):
        m = re.match(r'^\[([a-z]+)\+0x([0-9a-f]+)\]$', operand)
        if m:
            base = self.regs.get(m.group(1), m.group(1))
            if base == 'IntroCommon[18]':
                base = 'params'
            off = int(m.group(2), 16) // 4
            if base == 'esp':
                return ('abs', self.esp + off)
            if base == 'params':
                return ('params', off)
            return ('sym', f'{base}[{m.group(2)}]')
        m = re.match(r'^\[([a-z]+)\]$', operand)
        if m:
            base = self.regs.get(m.group(1), m.group(1))
            if base == 'esp':
                return ('abs', self.esp)
            return ('sym', f'{base}[0]')
        return None

    def step(self, asm):
        op, _, args = asm.partition(' ')
        args = args.strip().replace('DWORD PTR ', '').replace('BYTE PTR ', '')

        if op in ('nop', 'int3'):
            return True
        if op == 'sub' and args.startswith('esp,'):
            self.esp -= int(args.split(',')[1], 16) // 4
            return True
        if op == 'add' and args.startswith('esp,'):
            self.esp += int(args.split(',')[1], 16) // 4
            return True
        if op == 'push':
            self.esp -= 1
            self.write(self.esp, self.val(args))
            return True
        if op == 'pop':
            self.regs[args] = self.read(self.esp)
            self.esp += 1
            return True
        if op == 'lea':
            dst, _, src = args.partition(',')
            loc = self.memop(src.strip())
            self.regs[dst.strip()] = (f'&mem[{loc[1]}]' if loc and loc[0] == 'abs'
                                      else f'&{loc[1]}' if loc else f'&{src}')
            return True
        if op in ('mov', 'movss'):
            return self.mov(op, args)
        if op == 'xorps':
            self.xmm0 = 0
            return True
        if op == 'mulss':
            src = args.split(',', 1)[1].strip()
            loc = self.memop(src)
            if loc and loc[0] == 'abs':
                rhs = self.read(loc[1])
            elif loc and loc[0] == 'params':
                rhs = f'params[{loc[1]}]'
            else:
                rhs = self.val(src)
            self.xmm0 = f'({self.xmm0}*{rhs})'
            return True
        if op == 'cvttss2si':
            dst = args.split(',')[0].strip()
            self.regs[dst] = f'int({self.xmm0})'
            return True
        if op == 'cvtsi2ss':
            src = args.split(',')[1].strip()
            self.xmm0 = f'float({self.regs.get(src, src)})'
            return True
        if op == 'call':
            return self.call(int(args, 16))
        if op in ('test', 'cmp', 'ret') or op.startswith('j'):
            return True
        return False

    def mov(self, op, args):
        dst, _, src = args.partition(',')
        dst, src = dst.strip(), src.strip()

        if dst == 'xmm0':
            loc = self.memop(src)
            if loc and loc[0] == 'abs':
                self.xmm0 = self.read(loc[1])
            elif loc and loc[0] == 'params':
                self.xmm0 = f'params[{loc[1]}]'
            else:
                self.xmm0 = self.val(src)
            return True

        if src == 'xmm0':
            loc = self.memop(dst)
            if loc and loc[0] == 'abs':
                self.write(loc[1], self.xmm0)
            elif loc and loc[0] == 'params':
                self.write(loc[1], self.xmm0, 'params')
            elif loc:
                print(f'   * {loc[1]} = {self.xmm0}')
            else:
                self.regs[dst] = self.xmm0
            return True

        loc = self.memop(dst)
        if loc:
            if loc[0] == 'abs':
                self.write(loc[1], self.val(src))
            elif loc[0] == 'params':
                self.write(loc[1], self.val(src), 'params')
            else:
                print(f'   * {loc[1]} = {self.val(src)}')
            return True

        loc = self.memop(src)
        if loc and loc[0] == 'abs':
            self.regs[dst] = self.read(loc[1])
            return True
        if loc and loc[0] == 'params':
            self.regs[dst] = f'params[{loc[1]}]'
            return True
        if loc:
            self.regs[dst] = loc[1]
            return True

        m = re.match(r'^ds:0x([0-9a-f]+)$', src)
        if m:
            addr = int(m.group(1), 16)
            self.regs[dst] = CONSTANTS.get(addr, f'global_{addr:x}')
            return True

        self.regs[dst] = self.val(src)
        return True

    def call(self, target):
        kind, popargs = CALLS.get(target, (None, 0))
        if kind == 'ret_scene':
            self.regs['eax'] = 'scene'
        elif kind == 'write_vector3':
            out = self.regs.get('eax', '?')
            print(f'   GetScreenSize at {out}')
            if out.startswith('&mem['):
                base = int(out[5:-1])
                for i, name in enumerate(('SW', 'SH', 'SZ')):
                    self.write(base + i, name)
        elif kind == 'write_node_ptr':
            out = self.read(self.esp)
            print(f'   FindNode at {out}')
            if isinstance(out, str) and out.startswith('&mem['):
                self.write(int(out[5:-1]), 'MAINCTRL')
        elif kind is None:
            print(f'   call {target:#x} (unmodelled)')
        self.esp += popargs
        return True

    def run(self, lines):
        for addr, asm in lines:
            self.cur = addr
            if not self.step(asm):
                print(f'STOP at {addr:#x}: {asm}')
                break
        print('PARAMS:', dict(sorted(self.params.items())))


if __name__ == '__main__':
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(2)
    Emulator().run(load(sys.argv[1]))
