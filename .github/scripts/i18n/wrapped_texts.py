#!/usr/bin/env python3
"""List interface texts that lupdate cannot see because a small helper wraps
translate() with a fixed context:

    QString slv_tr(const char* s) { return QCoreApplication::translate("StrategyLibraryView", s); }
    ... slv_tr("OPEN") ...

lupdate only reads literals inside tr() / translate() / QT_TR*_NOOP(), so these
never reach the .ts files and stay English in every language.

Usage (from fincept-qt/):
    python3 ../.github/scripts/i18n/wrapped_texts.py            # texts missing from any .ts file
    python3 ../.github/scripts/i18n/wrapped_texts.py out.json   # the same as [[context, text], ...]
Exit status 1 when a text is missing.
"""
import glob
import json
import os
import re
import sys
import xml.etree.ElementTree as ET

LIT = r'"(?:[^"\\\n]|\\.)*"'
LITS = rf"((?:{LIT}\s*)+)"
# A function or lambda whose only job is translate("Context", its argument) or Class::tr(its argument).
FUNC = re.compile(
    r"(?:QString\s+(?P<f>\w+)\s*\(\s*const\s+char\s*\*\s*(?P<a>\w+)[^)]*\)\s*(?:const\s*)?\{"
    r"|auto\s+(?P<l>\w+)\s*=\s*\[[^\]]*\]\s*\(\s*const\s+char\s*\*\s*(?P<b>\w+)[^)]*\)\s*(?:->\s*QString\s*)?\{)"
    r"\s*return\s+(?:(?:::)?QCoreApplication::translate\(\s*(?P<ctx>\"[^\"]+\"|\w+)\s*,\s*(?P<c>\w+)\s*[^;]*\)"
    r"|(?P<cls>[\w:]+)::tr\(\s*(?P<d>\w+)[^;]*\))\s*;")
ESC = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "'": "'", "r": "\r"}


def unquote(lits):
    raw = "".join(m.group(0)[1:-1] for m in re.finditer(LIT, lits))
    raw = re.sub(r"\\x([0-9a-fA-F]{2})", lambda m: chr(int(m.group(1), 16)), raw)
    return re.sub(r"\\(.)", lambda m: ESC.get(m.group(1), m.group(1)), raw)


def code_only(text):
    """Comments blanked, strings kept."""
    return re.sub(rf'({LIT})|//[^\n]*|/\*.*?\*/', lambda m: m.group(1) or " ", text, flags=re.S)


def main():
    texts = {}
    shared = {}
    files = {p: code_only(open(p, encoding="utf-8", errors="replace").read())
             for p in glob.glob("src/**/*.cpp", recursive=True) + glob.glob("src/**/*.h", recursive=True)}
    local = {}
    for p, t in files.items():
        for m in FUNC.finditer(t):
            name, arg, used = m.group("f") or m.group("l"), m.group("a") or m.group("b"), m.group("c") or m.group("d")
            if arg != used:
                continue
            ctx = m.group("ctx")
            if ctx and not ctx.startswith('"'):
                k = re.search(rf"\b{ctx}\b(?:\[\])?\s*=\s*(\"[^\"]+\")", t)
                ctx = k.group(1) if k else None
            if ctx:
                ctx = ctx.strip('"')
            elif m.group("cls"):
                ns = re.search(r"^namespace\s+([\w:]+)\s*\{", t, re.M)
                ctx = f"{ns.group(1)}::{m.group('cls')}" if ns and "fincept" not in m.group("cls") else m.group("cls")
            if not ctx:
                continue
            local.setdefault(p, {})[name] = ctx
            if p.endswith(".h"):
                shared.setdefault(os.path.relpath(p, "src").replace("\\", "/"), {})[name] = ctx
    for p, t in files.items():
        # A helper of a header counts in the files that include that header.
        names = {n: c for h in re.findall(r'#include "([^"]+)"', t) for n, c in shared.get(h, {}).items() if n != "tr"}
        names.update(local.get(p, {}))
        for n, ctx in names.items():
            for m in re.finditer(rf"(?<![\w.>]){n}\(\s*{LITS}", t):
                texts.setdefault((ctx, unquote(m.group(1))), os.path.relpath(p, "src").replace("\\", "/"))
    missing = set()
    for f in sorted(glob.glob("translations/*.ts")):
        have = {(c.findtext("name"), m.findtext("source"))
                for c in ET.parse(f).getroot().findall("context") for m in c.findall("message")}
        missing |= {k for k in texts if k not in have and re.search(r"[A-Za-z]{2}", re.sub(r"%\w", "", k[1]))}
    print(f"{len(texts)} texts go through {sum(map(len, local.values()))} wrappers; {len(missing)} missing from the .ts files")
    if len(sys.argv) > 1:
        json.dump(sorted(missing), open(sys.argv[1], "w", encoding="utf-8"), ensure_ascii=False, indent=1)
    else:
        for c, s in sorted(missing):
            print(f"  {c} | {s[:90]!r} | {texts[(c, s)]}")
    return 1 if missing else 0


if __name__ == "__main__":
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
