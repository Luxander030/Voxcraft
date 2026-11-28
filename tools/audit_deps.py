#!/usr/bin/env python3
"""Audit vendored third-party code (CLAUDE.md §22 "dependency auditing").

Checks, for every directory under third_party/:
  1. integrity: each file's SHA-256 matches third_party/MANIFEST.sha256 (detects edits or tampering;
     an intentional upgrade regenerates the manifest with --update and is reviewed in the diff)
  2. licence: a licence text is present (a LICENSE file, or a licence block inside a single header)
  3. no unexpected files: everything on disk is listed in the manifest and vice versa
  4. used: at least one header of the library is included somewhere in src/ or tests/
Exit status 1 on any failure. Usage: audit_deps.py [--update]
"""
import hashlib, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TP = os.path.join(ROOT, "third_party")
MANIFEST = os.path.join(TP, "MANIFEST.sha256")

def files():
    out = []
    for d, _, fs in os.walk(TP):
        for f in fs:
            p = os.path.relpath(os.path.join(d, f), TP).replace(os.sep, "/")
            if p != "MANIFEST.sha256": out.append(p)
    return sorted(out)

def sha(p):
    with open(os.path.join(TP, p), "rb") as f: return hashlib.sha256(f.read()).hexdigest()

def includes():
    inc = set()
    for base in ("src", "tests"):
        for d, _, fs in os.walk(os.path.join(ROOT, base)):
            for f in fs:
                if f.endswith((".h", ".cpp", ".c", ".m", ".mm")):
                    for m in re.finditer(r'#\s*include\s*[<"]([^>"]+)[>"]', open(os.path.join(d, f), encoding="utf-8", errors="replace").read()):
                        inc.add(m.group(1).replace("\\", "/"))
    return inc

def main():
    have = files()
    if "--update" in sys.argv:
        with open(MANIFEST, "w", newline="\n") as f:
            for p in have: f.write(f"{sha(p)}  {p}\n")
        print(f"audit_deps: manifest updated ({len(have)} files)")
        return 0
    errors = []
    pinned = {}
    if os.path.exists(MANIFEST):
        for line in open(MANIFEST):
            h, p = line.strip().split("  ", 1); pinned[p] = h
    else:
        errors.append("missing third_party/MANIFEST.sha256 (run with --update)")
    for p in have:
        if p not in pinned: errors.append(f"unexpected file not in manifest: {p}")
        elif sha(p) != pinned[p]: errors.append(f"hash mismatch (modified vendored file): {p}")
    for p in pinned:
        if p not in have: errors.append(f"manifest lists missing file: {p}")
    inc = includes()
    for lib in sorted({p.split("/")[0] for p in have}):
        lf = [p for p in have if p.startswith(lib + "/")]
        has_licence = any(os.path.basename(p).upper().startswith(("LICENSE", "LICENCE", "COPYING")) for p in lf)
        if not has_licence:
            heads = [p for p in lf if p.endswith(".h")]
            has_licence = any(re.search(r"(licen[cs]e|public domain)", open(os.path.join(TP, p), errors="replace").read()[-6000:], re.I) for p in heads)
        if not has_licence: errors.append(f"{lib}: no licence text found")
        if not any(p in inc or p.split("/", 1)[1] in inc for p in lf if p.endswith(".h")):
            errors.append(f"{lib}: vendored but never included (remove it or use it)")
    for e in errors: print("error:", e)
    print(f"audit_deps: {len(have)} files in {len({p.split('/')[0] for p in have})} libraries, {len(errors)} problem(s)")
    return 1 if errors else 0

if __name__ == "__main__":
    sys.exit(main())
