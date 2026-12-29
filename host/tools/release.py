#!/usr/bin/env python3
"""Counts the program version up and writes the version history (host/CHANGELOG.md).

  release.py patch "Text"            a fix:                1.7.0 -> 1.7.1
  release.py minor "Text" "Text"     new functions:        1.7.1 -> 1.8.0
  release.py major "Text"            a fundamental change: 1.8.0 -> 2.0.0
  release.py                         shows the current version
  release.py --check COMMIT          fails if the program changed since COMMIT but the version did not

The build takes the number from the topmost entry, so it is kept in one place only.
"""
import datetime, pathlib, re, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
LOG = "host/CHANGELOG.md"
ENTRY = re.compile(r"^## (\d+)\.(\d+)\.(\d+) \(\d{4}-\d\d-\d\d\)$", re.M)
PROGRAM = ["host/src", "host/shim", "host/ui", "host/third_party", "host/CMakeLists.txt", "host/cmake", "src", "lib/ed25519"]


def version(text):
    m = ENTRY.search(text)
    if not m: sys.exit("Keine Version in " + LOG)
    return tuple(map(int, m.groups()))


def git(*a): return subprocess.run(["git", "-C", str(ROOT), *a], capture_output=True, text=True, encoding="utf-8")


def main(args):
    file = ROOT / LOG
    text = file.read_text(encoding="utf-8")
    now = version(text)
    show = lambda v: ".".join(map(str, v))
    if not args: return print(show(now))
    if args[0] == "--check" and len(args) == 2:
        old = git("show", args[1] + ":" + LOG)
        if old.returncode: return print("Kein Vergleich möglich, Version", show(now))
        files = git("diff", "--name-only", args[1], "HEAD", "--", *PROGRAM).stdout.split()
        if files and now <= version(old.stdout):
            sys.exit("Das Programm wurde geändert, die Version ist aber noch " + show(now) + ".\nBitte host/tools/release.py ausführen. Geändert: " + ", ".join(files))
        return print("Version", show(now), "ist in Ordnung")
    notes = [" ".join(a.split()) for a in args[1:] if a.strip()]
    if args[0] not in ("major", "minor", "patch") or not notes: sys.exit(__doc__)
    a, b, c = now
    new = {"major": (a + 1, 0, 0), "minor": (a, b + 1, 0), "patch": (a, b, c + 1)}[args[0]]
    entry = "## %s (%s)\n%s\n\n" % (show(new), datetime.date.today().isoformat(), "\n".join("- " + n for n in notes))
    at = ENTRY.search(text).start()
    file.write_text(text[:at] + entry + text[at:], encoding="utf-8", newline="\n")
    print(show(now), "->", show(new))


main(sys.argv[1:])
