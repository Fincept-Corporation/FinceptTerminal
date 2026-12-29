#!/usr/bin/env python3
"""ci_errors.py <log> [title]: every error of a build or test log, as annotations of the run.

A failed step shows only "Process completed with exit code 1" on the run's page, and the full log needs
a sign-in. This puts all errors of the log there at once: compiler, linker, CMake, ctest and self-tests,
each of them once. Always exits 0: the step that failed has failed already.
"""
import re
import sys

MAX_CHARS = 3800  # the runner cuts a message at 4096
MAX_NOTES = 9  # and shows ten per step

ERROR = re.compile(
    r": (?:fatal )?error(?::| [A-Z]+\d+)"  # gcc, clang, cl, link
    r"|^(?:ld|collect2|clang(?:\+\+)?|ninja|cmake)(?:\.\w+)?: (?:fatal )?error"
    r"|undefined reference to|multiple definition of|^Undefined symbols|^\s+\"\S.*\", referenced from:"
    r"|^CMake Error|No rule to make target"
    r"|^FAIL!|^\s+Loc: \[|^\s+(?:Actual|Expected)\b|^QFATAL|\*\*\*(?:Failed|Exception|Timeout|Not Run)"
    r"|^\s*\[?FAIL\b|^::error|Segmentation fault|Trace/BPT trap|Assertion .* failed"
)
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")


def errors(text):
    seen, out = set(), []
    lines = [line.rstrip() for line in ANSI.sub("", text).splitlines()]
    for i, line in enumerate(lines):
        if not ERROR.search(line) or line.endswith("***Not Run   0.00 sec"):
            continue
        field = re.match(r"(.*: error: missing initializer for member )", line)
        if field:  # one line for a place, not one for every field
            if field[1] in seen:
                continue
            seen.add(field[1])
        elif re.search(r"[/\\]include[/\\]\S*: (?:fatal )?error", line):  # in a header of Qt: who used it?
            used = [x for x in lines[max(0, i - 25) : i] if re.search(r"(?:src|tests)/\S+:\d+:\d+", x)]
            line += f"  <- {used[-1].strip()}" if used else ""
        # The runner's own prefix and the checkout folder say nothing about the error.
        short = re.sub(r"^::error[^:]*::", "", line)
        short = re.sub(r"\S*?fincept-qt[/\\](?=(?:src|tests|build|third_party)[/\\])", "", short)[:700]
        if short not in seen:
            seen.add(short)
            out.append(short)
    return out


def notes(lines):
    out = [""]
    for line in lines:
        if out[-1] and len(out[-1]) + len(line) + 1 > MAX_CHARS:
            out.append("")
        out[-1] += ("\n" if out[-1] else "") + line
    return [n for n in out if n]


def main():
    path = sys.argv[1]
    title = sys.argv[2] if len(sys.argv) > 2 else "Errors"
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            found = errors(f.read())
    except OSError as e:
        print(f"::warning::{path}: {e.strerror}")
        return
    parts = notes(found)
    for i, part in enumerate(parts[:MAX_NOTES]):
        message = part.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
        print(f"::error title={title} {i + 1}/{len(parts)}::{message}")
    if not found:
        print(f"::warning::No error line was recognised in {path}; see the log of the failed step.")


if __name__ == "__main__":
    main()
