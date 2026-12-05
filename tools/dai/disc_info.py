#!/usr/bin/env python3
"""
disc_info.py - survey an Xbox 360 game disc (or an extracted copy of one).

Step 0 of the Inquisition assessment (docs/DAI-PLAN.md). Origins' runtime reads its game
data as Eclipse-engine archives (.erf, .gda, .tlk) straight from the disc image. A
Frostbite title stores its data as tables of contents, superbundles and content
archives (.toc, .sb, .cas, .cat) instead, so before any port work this answers:

  * which executables the disc holds, and what each one says it is;
  * what the data is made of: file types by count and size;
  * which engine's layout this looks like, by those file types;
  * how big it is, and where the bulk sits.

Nothing here assumes Inquisition's IDs or layout: it reports what it finds. Point it at
each disc of a multi-disc set.

Usage:
  python tools/dai/disc_info.py <disc.iso | extracted-folder> [--tree DEPTH] [--json]
"""
import argparse
import collections
import json
import os
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import xexlib  # noqa: E402

ATTR_DIRECTORY = 0x10

# File types that identify an engine's data layout. Indicative, not proof: the point is
# to see at a glance whether the inherited archive readers have anything to read.
ENGINE_MARKERS = {
    "Frostbite": {".toc", ".sb", ".cas", ".cat", ".ebx", ".res", ".chunk"},
    "Eclipse (Origins)": {".erf", ".gda", ".tlk", ".mmh", ".msh", ".phy", ".dazip"},
    "Unreal": {".xxx", ".upk", ".u", ".umap"},
}
EXECUTABLE_TYPES = {".xex", ".xexp"}


class DiscSource:
    """Uniform walk over a disc image or a folder: yields (path, size, reader)."""

    def __init__(self, path):
        self.path = pathlib.Path(path)
        self.disc = None
        if self.path.is_dir():
            self.kind = "folder"
            self.base = None
            return
        import dao_iso  # noqa: E402
        try:
            self.disc = dao_iso.Xdvdfs(str(self.path))
        except ValueError as e:
            raise SystemExit("error: %s" % e)
        self.kind = "disc image"
        self.base = self.disc.base

    def walk(self):
        if self.disc is None:
            for dirpath, _dirs, files in os.walk(self.path):
                for name in files:
                    full = pathlib.Path(dirpath) / name
                    rel = full.relative_to(self.path).as_posix()
                    yield rel, full.stat().st_size
            return
        stack = [""]
        while stack:
            folder = stack.pop()
            for name, _sector, size, attr in self.disc.listdir(folder) or []:
                rel = "%s/%s" % (folder, name) if folder else name
                if attr & ATTR_DIRECTORY:
                    stack.append(rel)
                else:
                    yield rel, size

    def read(self, rel, limit=None):
        if self.disc is None:
            with open(self.path / rel, "rb") as f:
                return f.read(limit) if limit else f.read()
        return self.disc.read_file(rel, limit=limit)


def survey(source):
    files = sorted(source.walk())
    by_type = collections.defaultdict(lambda: [0, 0])
    for rel, size in files:
        ext = pathlib.PurePosixPath(rel).suffix.lower() or "(none)"
        by_type[ext][0] += 1
        by_type[ext][1] += size

    executables = []
    for rel, size in files:
        if pathlib.PurePosixPath(rel).suffix.lower() not in EXECUTABLE_TYPES:
            continue
        entry = {"path": rel, "size": size}
        try:
            # The header region is enough for identity; 256 KB covers any real one.
            info = xexlib.parse_headers(source.read(rel, limit=0x40000))
            entry.update(info.get("execution", {}))
            entry["compression"] = xexlib.COMPRESSION.get(info.get("compression"), "?")
        except (xexlib.XexError, Exception) as e:  # a truncated read of a huge header
            entry["error"] = str(e)
        executables.append(entry)

    extensions = set(by_type)
    engines = {name: sorted(extensions & marks)
               for name, marks in ENGINE_MARKERS.items() if extensions & marks}
    return {
        "source": str(source.path),
        "kind": source.kind,
        "partition_base": source.base,
        "file_count": len(files),
        "total_bytes": sum(s for _, s in files),
        "executables": executables,
        "types": {k: {"files": v[0], "bytes": v[1]} for k, v in by_type.items()},
        "engine_markers": engines,
        "largest": [{"path": p, "bytes": s}
                    for p, s in sorted(files, key=lambda f: -f[1])[:15]],
        "files": files,
    }


def mib(n):
    return "%.1f MiB" % (n / 1048576.0)


def print_tree(source, depth):
    def walk(folder, level):
        if source.disc is None:
            base = source.path / folder if folder else source.path
            items = sorted(((p.name, p.is_dir()) for p in base.iterdir()),
                           key=lambda e: e[0].lower())
        else:
            items = [(n, bool(a & ATTR_DIRECTORY))
                     for n, _s, _z, a in source.disc.listdir(folder) or []]
        for name, is_dir in items:
            print("  " * (level + 1) + name + ("/" if is_dir else ""))
            if is_dir and level + 1 < depth:
                walk("%s/%s" % (folder, name) if folder else name, level + 1)
    print("tree (depth %d)" % depth)
    walk("", 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("source", help="disc image, or a folder with the disc's files")
    ap.add_argument("--tree", type=int, default=2, metavar="DEPTH",
                    help="print the folder tree to this depth (0: none)")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args()

    source = DiscSource(a.source)
    s = survey(source)
    if a.json:
        s.pop("files")
        print(json.dumps(s, indent=1, sort_keys=True))
        return 0

    print("%s (%s)" % (s["source"], s["kind"]))
    if s["partition_base"] is not None:
        print("  game partition at 0x%X" % s["partition_base"])
    print("  %d files, %s" % (s["file_count"], mib(s["total_bytes"])))

    print("executables")
    if not s["executables"]:
        print("  none found")
    for e in s["executables"]:
        if "error" in e:
            print("  %-40s %s  (unreadable header: %s)" % (e["path"], mib(e["size"]), e["error"]))
            continue
        print("  %-40s %s" % (e["path"], mib(e["size"])))
        print("      title %s  media %s  version %s  disc %s of %s  compression %s"
              % (e.get("title_id", "?"), e.get("media_id", "?"), e.get("version", "?"),
                 e.get("disc", "?"), e.get("disc_count", "?"), e["compression"]))

    print("engine markers")
    if not s["engine_markers"]:
        print("  none of the known layouts")
    for engine, exts in s["engine_markers"].items():
        print("  %-18s %s" % (engine, " ".join(exts)))

    print("file types (by size)")
    for ext, v in sorted(s["types"].items(), key=lambda kv: -kv[1]["bytes"])[:25]:
        print("  %-10s %7d files  %s" % (ext, v["files"], mib(v["bytes"])))

    print("largest files")
    for f in s["largest"]:
        print("  %-60s %s" % (f["path"], mib(f["bytes"])))

    if a.tree:
        print_tree(source, a.tree)
    return 0


if __name__ == "__main__":
    sys.exit(main())
