#!/usr/bin/env python3
"""List which patches touch files that the kernel build in argv[1] really used."""
import os, re, sys
build, root = sys.argv[1], "src/openwrt-kernel/target/linux"
used = set()
for d, _, fs in os.walk(build):
    for f in fs:
        if f.startswith(".") and f.endswith(".cmd"):
            for t in re.findall(r"[\w./+-]+\.(?:c|h|S|dts|dtsi)\b", open(os.path.join(d, f), errors="replace").read()):
                p = os.path.normpath(t)
                used.add(p.split("/linux-custom/")[-1])
for d in ("generic/backport-6.18", "generic/pending-6.18", "generic/hack-6.18", "realtek/patches-6.18"):
    n = 0; keep = []
    for p in sorted(os.listdir(f"{root}/{d}")):
        if not p.endswith(".patch"): continue
        n += 1
        files = re.findall(r"^\+\+\+ [^/\s]+/(\S+)", open(f"{root}/{d}/{p}", errors="replace").read(), re.M)
        hit = [f for f in files if f in used]
        meta = [f for f in files if os.path.basename(f).startswith(("Kconfig", "Makefile"))]
        if hit or (meta and d.startswith("realtek")): keep.append((p, len(hit), len(files)))
    print(f"## {d}: {len(keep)} of {n} touch compiled code")
    for k in keep: print("  %s  (%d/%d files)" % k)
