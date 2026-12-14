#!/usr/bin/env python3
"""Carry just the bytes a dai_host run read from one machine to another.

A run with WARDEN_READ_LOG=<log> writes one line per file read: host path, offset,
length. `pack` merges those ranges and stores them, with each file's full size, in
one compressed archive (often a few MB where the files hold many GB). `unpack`
rebuilds the files as sparse files of the right size with those bytes in place, so
the same run can be replayed - under a debugger, say - where the data isn't.

  pack_reads.py pack   <read log> <root> <out.tar.xz> [--map FROM=TO]
  pack_reads.py unpack <in.tar.xz> <root>

<root> is the folder the logged paths are under (for instance /root/dai): paths are
stored relative to it. --map rewrites a logged path prefix before it is opened, for
packing on another OS than the run (e.g. --map /root/dai=//wsl$/dai/root/dai).
The archive holds game data: keep it out of the repository.
"""

import argparse
import io
import json
import os
import pathlib
import sys
import tarfile


def merged_ranges(log_path):
    ranges = {}
    with open(log_path, encoding="utf-8", errors="replace") as log:
        for line in log:
            parts = line.rstrip("\n").split("\t")
            if len(parts) != 3:
                continue
            path, offset, length = parts[0], int(parts[1]), int(parts[2])
            ranges.setdefault(path, []).append((offset, offset + length))
    for path, spans in ranges.items():
        spans.sort()
        out = []
        for start, end in spans:
            if out and start <= out[-1][1]:
                out[-1] = (out[-1][0], max(out[-1][1], end))
            else:
                out.append((start, end))
        ranges[path] = out
    return ranges


def pack(args):
    root = args.root.rstrip("/")
    mapping = []
    for item in args.map or []:
        source, _, target = item.partition("=")
        mapping.append((source, target))
    manifest = {}
    total = 0
    with tarfile.open(args.out, "w:xz") as tar:
        for path, spans in sorted(merged_ranges(args.log).items()):
            if not path.startswith(root + "/"):
                print("skipped (not under root): %s" % path, file=sys.stderr)
                continue
            relative = path[len(root) + 1:]
            local = path
            for source, target in mapping:
                if local.startswith(source):
                    local = target + local[len(source):]
            size = os.path.getsize(local)
            manifest[relative] = {"size": size, "ranges": spans}
            with open(local, "rb") as source_file:
                for start, end in spans:
                    source_file.seek(start)
                    data = source_file.read(end - start)
                    info = tarfile.TarInfo("ranges/%s@%d" % (relative, start))
                    info.size = len(data)
                    tar.addfile(info, io.BytesIO(data))
                    total += len(data)
        blob = json.dumps(manifest, indent=1).encode("utf-8")
        info = tarfile.TarInfo("manifest.json")
        info.size = len(blob)
        tar.addfile(info, io.BytesIO(blob))
    print("%d files, %d bytes of ranges -> %s (%d bytes)"
          % (len(manifest), total, args.out, os.path.getsize(args.out)))


def unpack(args):
    root = pathlib.Path(args.root)
    with tarfile.open(args.archive, "r:xz") as tar:
        manifest = json.load(tar.extractfile("manifest.json"))
        for relative, entry in manifest.items():
            target = root / relative
            if ".." in pathlib.PurePosixPath(relative).parts:
                raise SystemExit("bad path in archive: " + relative)
            target.parent.mkdir(parents=True, exist_ok=True)
            with open(target, "r+b" if target.exists() else "wb") as out:
                out.truncate(entry["size"])
                for start, _ in entry["ranges"]:
                    member = tar.extractfile("ranges/%s@%d" % (relative, start))
                    out.seek(start)
                    out.write(member.read())
    print("%d files rebuilt under %s" % (len(manifest), root))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("pack")
    p.add_argument("log")
    p.add_argument("root")
    p.add_argument("out")
    p.add_argument("--map", action="append")
    p.set_defaults(run=pack)
    u = sub.add_parser("unpack")
    u.add_argument("archive")
    u.add_argument("root")
    u.set_defaults(run=unpack)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
