#!/usr/bin/env python3
"""Lift the firmware MP3 decoder plugin (dev_flash/sys/external/flashMP3.pic)
that MotorStorm's MultiStream SPU task loads at run time, as relocatable SPU
code, and generate its registration.

How the task loads it (read from the task's own code, image 283218738,
loader function at LS 0x76C0, called from 0x7E98 with LS 0x19800):
  1. GET 0x80 bytes of a load header from the EA in the state block
     (0x0140D380 + 0x1C, i.e. heap 0x13163D00) into LS 0x19800;
  2. from that header: word +4 = EA of the plugin image, word +8 = the
     image's first virtual address, word +12 = its size, word +16 = the
     entry virtual address; the entry pointer stored in the code slot
     LS 0x3BBB0 is 0x19800 + (entry - first vaddr);
  3. GET the image (size rounded up to 128) into LS 0x19800 in pieces of at
     most 16 KB, overwriting the header.
With the plugin's e_entry this gives LS 0x20C20, which is where the boot logs
see the call land. So the plugin's virtual address V sits at LS
0x19800 + V - first_vaddr.

Because the image arrives in several GETs, no single transfer holds the whole
code; the runtime's spu_overlay_register_embedded_reloc() maps a module whose
head arrived in one GET once the remaining bytes have landed in later GETs
(toolkit change "embedded modules streamed in pieces").

What is lifted and registered: the plugin's .text only (code, without the
16-byte .SpuGUID header in front of it and the .rodata tables behind it), at
canon 0x20000 + vaddr, with the ELF's function symbols as entry points.

Input : the user's own firmware file (never commit it or anything made from it).
Output: <out>/fmp3/spu_recomp.{c,h} and <out>/flashmp3_register.c, by default
        work/fw_private/flashmp3 (gitignored).

Usage: python lift_flashmp3.py [flashMP3.pic] [--out DIR] [--ps3recomp DIR]
"""
import argparse
import json
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
DEFAULT_PIC = os.path.expanduser("~/.config/rpcs3/dev_flash/sys/external/flashMP3.pic")
DEFAULT_OUT = os.path.join(WORK, "fw_private", "flashmp3")
DEFAULT_PS3RECOMP = os.path.join(os.path.dirname(WORK), "ps3recomp")

CANON_BASE = 0x20000       # LS base the lift assumes for virtual address 0
IMAGE_ID = 0x464D3301      # 'FM3' + 1: not 0x5049xxxx (DSP modules), not a task-image id
PREFIX = "fmp3_"
EM_SPU = 23


def parse_elf(elf):
    if elf[:4] != b"\x7fELF" or elf[4] != 1 or elf[5] != 2:
        raise SystemExit("not a 32-bit big-endian ELF")
    (_type, machine, _ver, entry, phoff, shoff, _flags, _ehsize, phentsize, phnum,
     shentsize, shnum, shstrndx) = struct.unpack(">HHIIIIIHHHHHH", elf[16:52])
    if machine != EM_SPU:
        raise SystemExit("not an SPU ELF (e_machine %d)" % machine)
    phdrs = [struct.unpack(">8I", elf[phoff + i * phentsize:phoff + i * phentsize + 32])
             for i in range(phnum)]
    shdrs = [struct.unpack(">10I", elf[shoff + i * shentsize:shoff + i * shentsize + 40])
             for i in range(shnum)]
    stroff = shdrs[shstrndx][4]

    def cstr(off):
        return elf[off:elf.index(b"\0", off)].decode("ascii", "replace")

    sections = {cstr(stroff + s[0]): s for s in shdrs}
    symbols = []
    if ".symtab" in sections:
        st = sections[".symtab"]
        strtab = shdrs[st[6]][4]
        for o in range(st[4], st[4] + st[5], 16):
            name, value, size, info, _other, shndx = struct.unpack(">IIIBBH", elf[o:o + 16])
            symbols.append((cstr(strtab + name), value, size, info & 15, info >> 4, shndx))
    return entry, phdrs, sections, symbols


def text_entries(sections, symbols, text_lo, text_hi):
    """Function symbols in .text, sized up to the next symbol (or the end of .text)
    when the ELF gives 0 (the hand-written event-call stub)."""
    starts = sorted({v for (n, v, sz, typ, bind, ndx) in symbols
                     if n and typ in (0, 2) and text_lo <= v < text_hi and not n.startswith(".")})
    names = {}
    for (n, v, sz, typ, bind, ndx) in symbols:
        if n and typ in (0, 2) and text_lo <= v < text_hi:
            names.setdefault(v, (n, sz))
    out = []
    for i, v in enumerate(starts):
        n, sz = names[v]
        nxt = starts[i + 1] if i + 1 < len(starts) else text_hi
        out.append((n, v, sz or (nxt - v)))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pic", nargs="?", default=DEFAULT_PIC)
    ap.add_argument("--out", default=DEFAULT_OUT)
    ap.add_argument("--ps3recomp", default=DEFAULT_PS3RECOMP)
    a = ap.parse_args()
    tools = os.path.join(a.ps3recomp, "tools")
    elf = open(a.pic, "rb").read()
    entry, phdrs, sections, symbols = parse_elf(elf)
    if ".text" not in sections:
        raise SystemExit("no .text section")
    _n, _t, _f, t_addr, t_off, t_size = sections[".text"][:6]
    text_hi = t_addr + t_size
    if not (t_addr <= entry < text_hi):
        raise SystemExit("e_entry 0x%X outside .text" % entry)
    first_vaddr = min(p[2] for p in phdrs if p[0] == 1 and p[5])
    code = elf[t_off:t_off + t_size]
    # Trailing padding is not code: stop the lift at the last non-zero word.
    end = len(code)
    while end > 16 and code[end - 4:end] == b"\0\0\0\0":
        end -= 4
    code_end = t_addr + ((end + 15) & ~15)
    canon = CANON_BASE + t_addr

    funcs = text_entries(sections, symbols, t_addr, text_hi)
    if not any(v == entry for _n, v, _s in funcs):
        funcs.append(("entry", entry, 4))
    d = os.path.join(a.out, "fmp3")
    os.makedirs(d, exist_ok=True)
    raw = os.path.join(d, "code.bin")
    wrapped = os.path.join(d, "code.elf")
    open(raw, "wb").write(code)
    syms = ",".join("%s:0x%X:0x%X" % (n, CANON_BASE + v, s) for n, v, s in funcs)
    subprocess.run([sys.executable, os.path.join(tools, "wrap_spu_elf.py"), raw,
                    "--base", hex(canon), "--entry", hex(CANON_BASE + entry),
                    "--symbols", syms, "--out", wrapped],
                   check=True, stdout=subprocess.DEVNULL)
    cmd = [sys.executable, os.path.join(tools, "spu_lifter.py"), wrapped,
           "--auto-functions", wrapped, "--reloc", "--symbol-prefix", PREFIX,
           "--code-end", hex(CANON_BASE + code_end),
           "--extra-funcs", ",".join(hex(CANON_BASE + v) for _n, v, _s in funcs),
           "--report", os.path.join(d, "lift_report.json"), "-o", d]
    r = subprocess.run(cmd, capture_output=True, text=True)
    open(os.path.join(d, "lift.log"), "w").write(r.stdout + r.stderr)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr)
        raise SystemExit("lift failed")
    src = open(os.path.join(d, "spu_recomp.c")).read()
    unsupported = src.count("spu_unsupported(")
    lifted = sorted({int(x, 16) for x in __import__("re").findall(
        r"\b%sspu_func_([0-9A-Fa-f]{5,8})\s*\(" % PREFIX, src)})
    missing = [n for n, v, _s in funcs if (CANON_BASE + v) not in lifted]

    print("flashMP3.pic: e_entry 0x%X, first vaddr 0x%X, .text 0x%X..0x%X (code to 0x%X)"
          % (entry, first_vaddr, t_addr, text_hi, code_end))
    print("lifted at canon 0x%X: %d functions, %d named entries, unsupported=%d"
          % (canon, len(lifted), len(funcs), unsupported))
    for n, v, s in funcs:
        print("  entry %-28s vaddr 0x%05X canon 0x%05X LS@0x19800 0x%05X"
              % (n, v, CANON_BASE + v, 0x19800 + v - first_vaddr))
    if missing:
        print("WARNING: entries not lifted as functions: " + ", ".join(missing))
    json.dump({"entry": entry, "first_vaddr": first_vaddr, "text": [t_addr, text_hi],
               "canon": canon, "image_id": IMAGE_ID, "unsupported": unsupported,
               "functions": [hex(x) for x in lifted],
               "entries": [{"name": n, "vaddr": v} for n, v, _s in funcs]},
              open(os.path.join(d, "summary.json"), "w"), indent=1)

    with open(os.path.join(a.out, "flashmp3_register.c"), "w") as f:
        f.write("/* Generated by work/tools/lift_flashmp3.py from the user's own firmware\n"
                " * (flashMP3.pic) -- firmware-derived; never commit or distribute. */\n")
        f.write("#include <stdint.h>\n\n")
        f.write("extern void spu_begin_image(int image_id);\n")
        f.write("extern int spu_overlay_register_embedded_reloc(const uint8_t* code, uint32_t span,\n"
                "                                               uint32_t canon, int image_id);\n")
        f.write("extern void %sspu_recomp_register(void);\n\n" % PREFIX)
        f.write("/* .text, vaddr 0x%X..0x%X; the MultiStream task streams the plugin into LS\n"
                " * 0x19800 (= vaddr 0x%X) in <=16 KB GETs and calls e_entry 0x%X (LS 0x%05X). */\n"
                % (t_addr, text_hi, first_vaddr, entry, 0x19800 + entry - first_vaddr))
        f.write("static const uint8_t fmp3_code[%d] = {" % len(code))
        for i, b in enumerate(code):
            f.write(("\n    " if i % 16 == 0 else "") + "0x%02X," % b)
        f.write("\n};\n")
        f.write("\n__attribute__((constructor)) static void flashmp3_register(void)\n{\n")
        f.write("    spu_begin_image(%d); %sspu_recomp_register();\n" % (IMAGE_ID, PREFIX))
        f.write("    spu_overlay_register_embedded_reloc(fmp3_code, %d, 0x%X, %d);\n"
                % (len(code), canon, IMAGE_ID))
        f.write("    spu_begin_image(0);\n}\n")
    print("wrote %s and %s" % (os.path.join(d, "spu_recomp.c"),
                               os.path.join(a.out, "flashmp3_register.c")))
    return 0 if unsupported == 0 and not missing else 1


if __name__ == "__main__":
    sys.exit(main())
