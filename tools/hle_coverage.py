import json, re, sys, glob, collections
root = sys.argv[1]
sys.path.insert(0, root + "/tools")
from nid_database import get_default_db, compute_nid
imports = json.load(open(sys.argv[2]))
hle = open(sys.argv[3]).read()
static = set(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{6,8})", hle))
# names that appear as string literals in runtime/libs (ctx/fast registration tables)
dyn = {}
for p in glob.glob(root + "/runtime/**/*.c*", recursive=True) + glob.glob(root + "/libs/**/*.c*", recursive=True):
    if "/tests/" in p: continue
    for s in re.findall(r'"([A-Za-z_][A-Za-z0-9_]{2,63})"', open(p, encoding="latin1").read()):
        dyn[compute_nid(s)] = s
db = get_default_db()
try: db.load_implemented(root)
except Exception: pass
per = collections.defaultdict(lambda: [0, 0, 0, []])
for imp in imports:
    nid = int(imp["nid"], 16)
    r = db.lookup_nid(nid)
    name = r[1] if r else dyn.get(nid, "?")
    e = per[imp["library"]]
    e[0] += 1
    if nid in static: e[1] += 1
    elif nid in dyn: e[2] += 1
    else: e[3].append(f"{name} ({nid:#010x})")
tot = sum(v[0] for v in per.values()); s = sum(v[1] for v in per.values()); d = sum(v[2] for v in per.values())
print("| library | imports | static table | name-table (runtime) | missing |\n|---|---|---|---|---|")
for lib, (n, a, b, miss) in sorted(per.items(), key=lambda x: -len(x[1][3])):
    print(f"| {lib} | {n} | {a} | {b} | {len(miss)} |")
print(f"\nTOTAL: {s} static + {d} name-table = {s+d}/{tot} ({100*(s+d)/tot:.1f}%); missing {tot-s-d}\n")
for lib, (n, a, b, miss) in sorted(per.items()):
    if miss: print(f"- **{lib}**: " + ", ".join(miss))
