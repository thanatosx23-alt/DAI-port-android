#!/usr/bin/env python3
"""
import_gap.py - how much of what an executable needs does the inherited runtime provide?

Step 0 of the Inquisition assessment (docs/DAI-PLAN.md). The runtime inherited from the
Origins port implements the kernel and XAM imports *Origins* calls, each as a strong
`PPC_FUNC(__imp__<Name>)` definition (docs/IMPORTS.md), plus the kernel variables it
reads (warden_kernel_variables.cc). Every other import links to a weak stub that fails.

Given another executable, this loads it with the app's own loader, names each import
through Xenia's export tables, and sorts them:

  implemented   a strong definition (or a known variable) exists in the runtime
  missing       the title imports it and nothing implements it - it would hit a stub

With --compare it also loads a second executable (say, your Origins default.xex) and
marks which imports are new relative to it - the ones nobody has had to think about yet.

This measures the import *surface*, not the work: an implemented import can still be
wrong for a title that uses it differently, and a missing one may never be called. It
is a first map, which is what it is for.

Usage:
  python tools/dai/import_gap.py <default.xex | disc.iso> [--compare other.xex]
                                 [--report docs/data/dai-import-gap.md]
"""
import argparse
import collections
import pathlib
import re
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import xexlib  # noqa: E402
from xex_info import read_executable  # noqa: E402

CPP = xexlib.ROOT / "app" / "src" / "main" / "cpp"
STRONG = re.compile(r"^\s*PPC_FUNC\(__imp__(\w+)\)", re.M)
VARIABLE = re.compile(r'\{\s*k\w+\s*,\s*\{\s*"(\w+)"\s*,')

# Subsystem by name prefix: where an unimplemented import would have to be written.
FAMILIES = [
    ("NetDll_", "network (answers as unplugged: warden_net.cc)"),
    ("XMA", "audio decoder (warden_xma*.cc)"),
    ("XAudio", "audio (warden_audio*.cc)"),
    ("Vd", "video driver (warden_video.cc, warden_gpu*.cc)"),
    ("Xam", "XAM: profiles, UI, content (warden_xam*.cc)"),
    ("XNotify", "XAM notifications (warden_xam.cc)"),
    ("Xex", "executable/module (warden_imports_kernel.cc)"),
    ("Ke", "kernel: threads, sync, time (warden_threads.cc, warden_objects.cc)"),
    ("Ex", "kernel: executive (warden_imports_kernel.cc)"),
    ("Nt", "kernel: files, memory, objects (warden_fs.cc, warden_memory.cc)"),
    ("Io", "kernel: I/O (warden_fs.cc)"),
    ("Ob", "kernel: objects (warden_objects.cc)"),
    ("Mm", "kernel: memory manager (warden_memory.cc)"),
    ("Rtl", "kernel: runtime library (warden_imports_kernel.cc)"),
    ("Hal", "kernel: HAL (warden_imports_kernel.cc)"),
    ("Xe", "kernel: crypto/keys (warden_imports_kernel.cc)"),
    ("Xbox", "kernel variables (warden_kernel_variables.cc)"),
    ("Xui", "XUI (likely unused by a title with its own UI)"),
]


def family(name):
    for prefix, label in FAMILIES:
        if name.startswith(prefix):
            return label
    return "other"


def runtime_provides():
    """(function names, variable names) the inherited runtime implements."""
    functions, variables = set(), set()
    for path in sorted(CPP.glob("*.cc")):
        text = path.read_text(encoding="utf-8", errors="replace")
        functions.update(STRONG.findall(text))
        if path.name == "warden_kernel_variables.cc":
            variables.update(VARIABLE.findall(text))
    return functions, variables


def named_imports(source, inner):
    blob, label = read_executable(source, inner)
    with tempfile.TemporaryDirectory() as tmp:
        xex = pathlib.Path(tmp) / "default.xex"
        xex.write_bytes(blob)
        try:
            _fields, imports = xexlib.load_image(xex)
        except xexlib.XexError as e:
            raise SystemExit("error: the app's loader cannot read %s: %s\n"
                             "That is itself the first finding: see docs/DAI-PLAN.md, "
                             "step 0." % (label, e))
    names = xexlib.export_tables()
    out = {}
    # A function import has two records, its address (type 0, "var") and its thunk
    # (type 1, "func"): only Xenia's table says whether an export is a variable.
    thunked = {(lib, o) for lib, o, kind, _slot in imports if kind == "func"}
    for lib, ordinal, _kind, _slot in imports:
        name, xkind = names.get((lib, ordinal), ("%s#%04X" % (lib, ordinal), ""))
        if xkind:
            kind = "var" if xkind == "kVariable" else "func"
        else:
            kind = "func" if (lib, ordinal) in thunked else "var"
        out[name] = {"library": lib, "ordinal": ordinal, "type": kind}
    return label, out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("source", help="a default.xex, or a disc image holding one")
    ap.add_argument("--path", default="default.xex", help="executable inside a disc image")
    ap.add_argument("--compare", metavar="XEX_OR_ISO",
                    help="a second executable (e.g. Origins') to mark new imports against")
    ap.add_argument("--report", metavar="FILE.md", help="also write a Markdown report")
    a = ap.parse_args()

    label, imports = named_imports(a.source, a.path)
    other_label, other = (None, None)
    if a.compare:
        other_label, other = named_imports(a.compare, "default.xex")
    functions, variables = runtime_provides()

    rows = []
    for name, imp in sorted(imports.items()):
        have = name in (variables if imp["type"] == "var" else functions)
        rows.append({
            "name": name, **imp, "implemented": have,
            "new": (other is not None and name not in other),
            "family": family(name),
        })
    missing = [r for r in rows if not r["implemented"]]
    done = len(rows) - len(missing)

    lines = ["# Import gap: %s" % label, ""]
    lines.append("Generated by `tools/dai/import_gap.py`. Measures the import surface "
                 "only: see the tool's header for what that does and does not mean.")
    lines.append("")
    lines.append("- imports: **%d** (%d functions, %d variables)"
                 % (len(rows), sum(r["type"] == "func" for r in rows),
                    sum(r["type"] == "var" for r in rows)))
    lines.append("- implemented by the inherited runtime: **%d**" % done)
    lines.append("- missing (would reach a failing stub): **%d**" % len(missing))
    if other is not None:
        lines.append("- compared with %s (%d imports): %d new, %d of Origins' unused here"
                     % (other_label, len(other), sum(r["new"] for r in rows),
                        len(set(other) - set(imports))))
    lines.append("")
    lines.append("## Missing, by subsystem")
    by_family = collections.defaultdict(list)
    for r in missing:
        by_family[r["family"]].append(r)
    for fam in sorted(by_family, key=lambda f: -len(by_family[f])):
        lines.append("")
        lines.append("### %s (%d)" % (fam, len(by_family[fam])))
        lines.append("")
        for r in by_family[fam]:
            lines.append("- `%s` (%s %04X, %s)%s"
                         % (r["name"], r["library"], r["ordinal"], r["type"],
                            " - new" if r["new"] else ""))
    lines.append("")
    lines.append("## Implemented")
    lines.append("")
    for r in rows:
        if r["implemented"]:
            lines.append("- `%s`%s" % (r["name"], " - new" if r["new"] else ""))
    text = "\n".join(lines) + "\n"

    if a.report:
        path = pathlib.Path(a.report)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        print("wrote %s" % path)
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
