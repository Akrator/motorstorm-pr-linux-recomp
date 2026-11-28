import sys, glob, struct, re, os, hashlib
imgdir, eboot, outdir = sys.argv[1], sys.argv[2], sys.argv[3]
print("## Embedded SPU ELF images\n\n| # | file offset | size | entry | name(s) |\n|---|---|---|---|---|---|")
for p in sorted(glob.glob(imgdir + "/*.elf")):
    d = open(p, "rb").read()
    entry = struct.unpack(">I", d[24:28])[0]
    shoff, = struct.unpack(">I", d[32:36]); shentsize, shnum, shstrndx = struct.unpack(">HHH", d[46:52])
    names = []
    if shoff and shnum:
        sh = [struct.unpack(">10I", d[shoff+i*shentsize: shoff+i*shentsize+40]) for i in range(shnum)]
        strtab = sh[shstrndx]; so = strtab[4]
        for s in sh:
            nm = d[so+s[0]: d.index(b"\0", so+s[0])].decode("latin1")
            if nm == ".note.spu_name":
                blob = d[s[4]: s[4]+s[5]]
                names += [x.decode("latin1") for x in re.findall(rb"[\x20-\x7e]{4,}", blob) if x not in (b"SPUNAME",)]
    if not names:
        names = [x.decode() for x in re.findall(rb"[A-Za-z0-9_\-]{3,}\.(?:spu\.)?elf", d)][:2]
    m = re.search(r"at_([0-9A-F]+)", p)
    print(f"| {os.path.basename(p)[4:8]} | 0x{m.group(1)} | {len(d):,} | {entry:#x} | {', '.join(names) or '?'} |")
d = open(eboot, "rb").read()
os.makedirs(outdir, exist_ok=True)
print("\n## C0DEC0DE job modules (in EBOOT)\n\n| file offset | entryOffset | imageSize | f3 / f4 | sha1 | out |\n|---|---|---|---|---|---|")
for m in re.finditer(b"\xc0\xde\xc0\xde", d):
    o = m.start() - 32
    if o < 0: continue
    eo, sz, z1, z2 = struct.unpack(">4I", d[o+16:o+32])
    if not (0 < sz <= 0x40000 and eo < sz ):
        print(f"| {m.start():#x} | (not a header: eo={eo:#x} sz={sz:#x}) | | | |"); continue
    blob = d[o:o+sz]; h = hashlib.sha1(blob).hexdigest()[:12]
    fn = f"jobmod_{h}_e{eo:x}.bin"; open(os.path.join(outdir, fn), "wb").write(blob)
    print(f"| {o:#x} | {eo:#x} | {sz:,} | {z1:#x} / {z2:#x} | {h} | {fn} |")
