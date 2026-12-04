#!/usr/bin/env python3
# ================================================================================================
# File: elf_callgraph.py
# Brief: What a linked EE ELF keeps alive, function by function, for finding code to trim. The
# linker's --gc-sections already drops what nothing references, so what remains is referenced: this
# builds the reference graph of the linked image (jal/j targets, lui+addiu/ori/load/store address
# constructions, and aligned words in data sections that point at a function or data object; roots:
# the entry point and .ctors/.dtors) and its dominator tree. A node's dominated size is what would
# leave the link if it became unreachable (stubbed, compiled out), its own bytes included.
# Virtual calls go through vtables (data objects), so a virtual method shows a vtable as its only
# referrer whether or not anything calls it: check the source before removing one.
# This source code is released under the GNU GPL-3.0-or-later license.
# ================================================================================================
"""Reference graph and dominator tree of a linked EE ELF.

  elf_callgraph.py ELF top [N]            the functions dominating the most bytes
  elf_callgraph.py ELF show REGEX [N]     each matching function's dominated set, largest members first
  elf_callgraph.py ELF callers REGEX      each matching function's referrers
"""
import argparse
import bisect
import collections
import re
import struct
import subprocess
import sys

PREFIX = "mips64r5900el-ps2-elf-"
ROOT = ("root", 0)


def load_symbols(elf: str) -> tuple[dict, dict]:
    """Functions and data objects with a size, by address: (size, names), aliases merged."""
    out = subprocess.run([PREFIX + "nm", "-S", "-C", elf], capture_output=True, text=True, check=True).stdout
    funcs, datas = {}, {}
    for line in out.splitlines():
        parts = line.split(" ", 3)
        if len(parts) != 4:
            continue
        addr, size, kind, name = int(parts[0], 16), int(parts[1], 16), parts[2], parts[3]
        if size == 0:
            continue
        table = funcs if kind in "tTwW" else datas if kind in "dDrRbBvVgGsS" else None
        if table is None:
            continue
        if addr in table:
            table[addr] = (max(size, table[addr][0]), table[addr][1] + [name])
        else:
            table[addr] = (size, [name])
    return funcs, datas


def read_sections(elf: str) -> dict:
    """Allocated PROGBITS sections: name to (address, bytes)."""
    data = open(elf, "rb").read()
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    headers = [struct.unpack_from("<IIIIII", data, shoff + i * shentsize) for i in range(shnum)]
    strings = headers[shstrndx][4]
    result = {}
    for name, typ, flags, addr, off, size in headers:
        if flags & 2 and typ == 1:
            sname = data[strings + name:data.index(b"\0", strings + name)].decode()
            result[sname] = (addr, data[off:off + size])
    return result


class Index:
    """Finds the symbol whose range holds an address."""

    def __init__(self, table: dict):
        self.table = table
        self.starts = sorted(table)

    def find(self, addr: int):
        i = bisect.bisect_right(self.starts, addr) - 1
        if i >= 0 and addr < self.starts[i] + self.table[self.starts[i]][0]:
            return self.starts[i]
        return None


def build(elf: str) -> tuple[dict, dict, list]:
    funcs, datas = load_symbols(elf)
    fidx, didx = Index(funcs), Index(datas)
    nodes = {("f", a): (s, n[0]) for a, (s, n) in funcs.items()}
    nodes.update({("d", a): (s, n[0]) for a, (s, n) in datas.items()})

    def target(addr: int):
        f = fidx.find(addr)
        if f is not None:
            return ("f", f)
        d = didx.find(addr)
        return ("d", d) if d is not None else None

    edges = collections.defaultdict(set)
    ins_re = re.compile(r"^\s*([0-9a-f]+):\s+(\S+)\s*(.*)$")
    mem_re = re.compile(r"(-?(?:0x)?[0-9a-f]+)\((\w+)\)")
    proc = subprocess.Popen([PREFIX + "objdump", "-d", "--no-show-raw-insn", "-j", ".text", elf],
                            stdout=subprocess.PIPE, text=True, bufsize=1 << 20)
    regs, cur = {}, None
    for line in proc.stdout:
        m = ins_re.match(line)
        if not m:
            continue
        f = fidx.find(int(m.group(1), 16))
        if f != cur:
            cur, regs = f, {}
        if cur is None:
            continue
        src = ("f", cur)
        op, args = m.group(2), m.group(3).split("#")[0].strip()

        def link(value: int):
            t = target(value)
            if t is not None and t != src:
                edges[src].add(t)

        if op in ("jal", "j"):
            link(int(args.split()[0], 16))
            continue
        ops = [a.strip() for a in args.split(",")]
        if op == "lui" and len(ops) == 2:
            regs[ops[0]] = int(ops[1], 16) << 16
            continue
        if op in ("addiu", "daddiu", "ori") and len(ops) == 3 and ops[1] in regs:
            imm = int(ops[2], 0)
            value = (regs[ops[1]] | imm) if op == "ori" else (regs[ops[1]] + imm) & 0xFFFFFFFF
            link(value)
            regs[ops[0]] = value
            continue
        mm = mem_re.match(ops[-1]) if ops else None
        if mm and mm.group(2) in regs:
            link((regs[mm.group(2)] + int(mm.group(1), 0)) & 0xFFFFFFFF)
            if op.startswith("l") and ops[0] != mm.group(2):
                regs.pop(ops[0], None)
            continue
        if ops and ops[0] in regs and op not in ("sw", "sd", "sq", "sb", "sh"):
            regs.pop(ops[0], None)
    if proc.wait() != 0:
        raise RuntimeError("objdump failed")

    roots = set()
    for sname, (base, blob) in read_sections(elf).items():
        if sname in (".text", ".vutext", ".bootdata"):
            continue
        for off in range(0, len(blob) - 3, 4):
            t = target(struct.unpack_from("<I", blob, off)[0])
            if t is None:
                continue
            d = didx.find(base + off)
            if sname in (".ctors", ".dtors") or d is None:
                roots.add(t)  # constructors, and words in anonymous data: kept conservatively
            elif ("d", d) != t:
                edges[("d", d)].add(t)
    entry, = struct.unpack_from("<I", open(elf, "rb").read(), 0x18)
    roots.add(("f", fidx.find(entry)))
    return nodes, edges, list(roots)


def dominators(nodes: dict, edges: dict, roots: list):
    """Cooper, Harvey and Kennedy's iterative dominators; returns (idom, dominated sizes, preds)."""
    succ = dict(edges)
    succ[ROOT] = roots
    order, seen = [], {ROOT}
    stack = [(ROOT, iter(succ.get(ROOT, ())))]
    while stack:
        n, it = stack[-1]
        for m in it:
            if m not in seen:
                seen.add(m)
                stack.append((m, iter(succ.get(m, ()))))
                break
        else:
            stack.pop()
            order.append(n)
    order.reverse()
    num = {n: i for i, n in enumerate(order)}
    preds = collections.defaultdict(list)
    for n in order:
        for m in succ.get(n, ()):
            preds[m].append(n)
    idom = {ROOT: ROOT}
    changed = True
    while changed:
        changed = False
        for n in order[1:]:
            new = None
            for p in preds[n]:
                if p not in idom:
                    continue
                if new is None:
                    new = p
                    continue
                a, b = p, new
                while a != b:
                    while num[a] > num[b]:
                        a = idom[a]
                    while num[b] > num[a]:
                        b = idom[b]
                new = a
            if idom.get(n) != new:
                idom[n] = new
                changed = True
    sub = collections.Counter()
    for n in reversed(order[1:]):
        sub[n] += nodes[n][0]
        sub[idom[n]] += sub[n]
    return idom, sub, preds


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("elf", help="an unstripped linked ELF, such as build/release/d3bfg_unstripped.elf")
    parser.add_argument("command", choices=("top", "show", "callers"))
    parser.add_argument("pattern", nargs="?", help="a regular expression over demangled names (show, callers)")
    parser.add_argument("count", nargs="?", type=int, default=None)
    args = parser.parse_args()
    if args.command == "top" and args.pattern is not None and args.count is None and args.pattern.isdigit():
        args.count, args.pattern = int(args.pattern), None
    if args.command != "top" and args.pattern is None:
        parser.error(f"{args.command} needs a pattern")

    nodes, edges, roots = build(args.elf)
    idom, sub, preds = dominators(nodes, edges, roots)
    reachable = [k for k in idom if k in nodes]
    if args.command == "top":
        total = sum(s for k, (s, _) in nodes.items() if k[0] == "f")
        reached = sum(nodes[k][0] for k in reachable if k[0] == "f")
        print(f"functions {total} bytes, reachable {reached}")
        for k in sorted((k for k in reachable if k[0] == "f"), key=lambda k: -sub[k])[:args.count or 60]:
            print(f"{sub[k]:8d} {nodes[k][0]:6d}  {nodes[k][1][:130]}")
        return 0

    pattern = re.compile(args.pattern)
    children = collections.defaultdict(list)
    for k, d in idom.items():
        if k != d:
            children[d].append(k)
    for k in reachable:
        if not pattern.search(nodes[k][1]):
            continue
        print(f"\n{sub[k]:8d} dominated by {nodes[k][1][:120]} ({nodes[k][0]} own)")
        if args.command == "callers":
            for p in preds[k]:
                print(f"     <- {nodes[p][1][:120] if p in nodes else 'root (entry, constructors or anonymous data)'}")
            continue
        members, todo = [], [k]
        while todo:
            x = todo.pop()
            members.append(x)
            todo.extend(children[x])
        for x in sorted(members[1:], key=lambda x: -nodes[x][0])[:args.count or 15]:
            print(f"     {nodes[x][0]:6d} {x[0]} {nodes[x][1][:110]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
