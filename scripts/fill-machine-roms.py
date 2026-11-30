#!/usr/bin/env python3
"""Copies into a blueMSX Machines tree the ROMs its config.ini files name,
taken from an openMSX systemroms folder: by SHA1 (sysromsha1.txt), then by
file name, as Utils/SysRomLocator.c does. Usage: fill-machine-roms.py MACHINES SHA1TABLE ROMDIR [ROMDIR...] [--blue BLUEMSX_MACHINES] [--dry]
The original blueMSX Machines folder, if given, is tried first by path."""
import hashlib, os, re, shutil, sys

args = [a for a in sys.argv[1:] if a != "--dry"]
dry = "--dry" in sys.argv
blue = out = None
if "--out" in args:
    i = args.index("--out"); out = args[i + 1]; del args[i:i + 2]
if "--blue" in args:
    i = args.index("--blue"); blue = args[i + 1]; del args[i:i + 2]
machines, table, romdirs = args[0], args[1], args[2:]
byPath = {}
if blue:
    romdirs = [blue] + romdirs
    for root, _, files in os.walk(blue):
        for f in files:
            rel = os.path.relpath(os.path.join(root, f), blue).replace(os.sep, "/")
            byPath[rel.lower()] = os.path.join(root, f)
want = {}
for line in open(table, encoding="utf-8"):
    if line.startswith("#") or "\t" not in line: continue
    parts = line.rstrip("\n").split("\t")
    want[parts[0].lower()] = [h.lower() for h in parts[1:] if h]

byHash, byName = {}, {}
for root, _, files in (w for d in romdirs for w in os.walk(d, followlinks=True)):
    for f in files:
        p = os.path.join(root, f)
        try: h = hashlib.sha1(open(p, "rb").read()).hexdigest()
        except OSError: continue
        byHash.setdefault(h, p)
        byName.setdefault(f.lower(), p)

needed = set()
for m in os.listdir(machines):
    cfg = os.path.join(machines, m, "config.ini")
    if not os.path.isfile(cfg): continue
    for rel in re.findall(r'"Machines/([^"]+)"', open(cfg, encoding="latin-1").read()):
        needed.add((m, rel))

have = copied = 0
missing = {}
for m, rel in sorted(needed):
    dest = os.path.join(machines, *rel.split("/"))
    if os.path.isfile(dest): have += 1; continue
    src = byPath.get(rel.lower())
    if src is None:
      for h in want.get(rel.lower(), []):
        if h in byHash: src = byHash[h]; break
    if src is None: src = byName.get(os.path.basename(rel).lower())
    if src is None:
        missing.setdefault(rel, []).append(m); continue
    if out: dest = os.path.join(out, *rel.split("/"))
    if not dry:
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        shutil.copyfile(src, dest)
    copied += 1

broken = sorted({m for rels in missing.values() for m in rels})
print(f"ROM files named: {len(needed)}, already there: {have}, copied: {copied}, missing: {len(missing)}")
print(f"machines missing something: {len(broken)} of {sum(1 for m in os.listdir(machines) if os.path.isfile(os.path.join(machines, m, 'config.ini')))}")
for rel, ms in sorted(missing.items()): print(f"  {rel}  <- {', '.join(ms[:3])}{' ...' if len(ms) > 3 else ''}")
