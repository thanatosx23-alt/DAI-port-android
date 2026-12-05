#!/usr/bin/env python3
"""
assess_assets.py - the reference lists the assessment app ships, made at build time.

  exports.tsv          library, ordinal (hex), name, kind - Xenia's export tables
                       (BSD), read from the XenonRecomp checkout in third_party/
  runtime_imports.txt  "func Name" / "var Name" for every import the inherited runtime
                       implements, read from app/src/main/cpp the way import_gap.py does
  licences/xenia.txt   Xenia's licence, which the export names are under

Generated, not committed: they follow third_party/ and the runtime as they change.

Usage:
  python tools/dai/assess_assets.py <dest-dir>
"""
import pathlib
import shutil
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import xexlib  # noqa: E402
import import_gap  # noqa: E402


def generate(dest):
    dest = pathlib.Path(dest)
    (dest / "licences").mkdir(parents=True, exist_ok=True)
    tables = xexlib.export_tables()
    lines = ["# library\tordinal\tname\tkind - from Xenia's export tables (BSD licence)"]
    for (lib, ordinal), (name, kind) in sorted(tables.items()):
        lines.append("%s\t%04X\t%s\t%s" % (lib, ordinal, name, kind))
    (dest / "exports.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8")

    functions, variables = import_gap.runtime_provides()
    lines = ["func %s" % n for n in sorted(functions)] + ["var %s" % n for n in sorted(variables)]
    (dest / "runtime_imports.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    shutil.copyfile(xexlib.ROOT / "app" / "src" / "main" / "assets" / "licences" / "xenia.txt",
                    dest / "licences" / "xenia.txt")
    return len(tables), len(functions) + len(variables)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    exports, implemented = generate(sys.argv[1])
    print("exports.tsv: %d names; runtime_imports.txt: %d" % (exports, implemented))
