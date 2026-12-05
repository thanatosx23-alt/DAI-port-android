#!/usr/bin/env python3
"""
xex_info.py - what an Xbox 360 executable is, and whether the inherited loader reads it.

Step 0 of the Inquisition assessment (docs/DAI-PLAN.md). Origins' runtime was written
against one executable; before anything else, this says how a different one differs:

  * its identity: title and media ID, version, disc number;
  * its format: encryption and compression. Origins' is "basic"; if this one is LZX,
    the runtime's loader needs the LZX path added in this fork (warden_xex.cc);
  * the XDK it was built with (static libraries) and the kernel/XAM versions it links -
    a newer XDK than Origins' means kernel behaviour the runtime has never been asked for;
  * its imports, by library, and - with --image - by name, resolved through the same
    loader the app uses, which is also the test that the loader can read this file.

Reads a loose default.xex, or the executable straight out of a disc image.

Usage:
  python tools/dai/xex_info.py <default.xex | disc.iso> [--image] [--json]
  python tools/dai/xex_info.py <disc.iso> --path some/other.xex --image
"""
import argparse
import collections
import json
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import xexlib  # noqa: E402


def read_executable(path, inner):
    """Bytes of the executable: the file itself, or `inner` from a disc image."""
    path = pathlib.Path(path)
    with open(path, "rb") as f:
        magic = f.read(4)
    if magic == b"XEX2":
        return path.read_bytes(), str(path)
    import dao_iso  # noqa: E402 - only needed for disc images
    try:
        disc = dao_iso.Xdvdfs(str(path))
    except Exception as e:  # dao_iso raises plain exceptions for a non-disc
        raise SystemExit("error: %s is neither an XEX2 file nor a readable disc image (%s)"
                         % (path, e))
    try:
        blob = disc.read_file(inner)
    except FileNotFoundError:
        raise SystemExit("error: %s not found on the disc (list it with "
                         "python tools/dai/disc_info.py)" % inner)
    return blob, "%s:%s" % (path.name, inner)


def describe(info):
    lines = []
    ex = info.get("execution")
    if ex:
        lines.append("identity")
        lines.append("  title ID          %s" % ex["title_id"])
        lines.append("  media ID          %s" % ex["media_id"])
        lines.append("  version           %s (base %s)" % (ex["version"], ex["base_version"]))
        lines.append("  disc              %d of %d" % (ex["disc"], ex["disc_count"]))
    if "original_pe_name" in info:
        lines.append("  original PE name  %s" % info["original_pe_name"])

    lines.append("image")
    for key, label in (("image_base", "base"), ("entry_point", "entry point"),
                       ("image_size", "size")):
        if info.get(key) is not None:
            lines.append("  %-17s 0x%08X" % (label, info[key]))
    if "stack_size" in info:
        lines.append("  %-17s %d KB" % ("default stack", info["stack_size"] // 1024))
    if "tls" in info:
        t = info["tls"]
        lines.append("  TLS               %d slots, %d bytes at 0x%08X"
                     % (t["slots"], t["data_size"], t["raw_address"]))
    if "system_flags" in info:
        lines.append("  system flags      0x%08X" % info["system_flags"])

    lines.append("format")
    enc, comp = info.get("encryption"), info.get("compression")
    lines.append("  encryption        %s" % xexlib.ENCRYPTION.get(enc, "unknown (%s)" % enc))
    text = xexlib.COMPRESSION.get(comp, "unknown (%s)" % comp)
    if comp == 2:
        text += ", window 0x%X" % info["lzx_window"]
    elif comp == 1:
        text += ", %d blocks" % info["basic_blocks"]
    lines.append("  compression       %s" % text)

    libs = info.get("static_libraries")
    if libs:
        lines.append("static libraries (the XDK it was built with)")
        for lib in libs:
            lines.append("  %-10s %s" % (lib["name"], lib["version"]))

    imports = info.get("import_libraries") or []
    if imports:
        lines.append("import libraries")
        for lib in imports:
            lines.append("  %-14s %-14s (min %s)  %d records"
                         % (lib["name"], lib["version"], lib["min_version"], lib["records"]))

    lines.append("optional headers")
    for key, name, value in info["headers"]:
        lines.append("  0x%08X  %s" % (key, name))
    return lines


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("source", help="a default.xex, or a disc image holding one")
    ap.add_argument("--path", default="default.xex", help="executable inside a disc image")
    ap.add_argument("--image", action="store_true",
                    help="also load the image with the app's loader and name every import")
    ap.add_argument("--json", action="store_true", help="machine-readable output")
    a = ap.parse_args()

    blob, label = read_executable(a.source, a.path)
    try:
        info = xexlib.parse_headers(blob)
    except xexlib.XexError as e:
        raise SystemExit("error: %s: %s" % (label, e))
    for lib in info.get("import_libraries", []):
        lib.pop("slots", None)

    loaded = None
    if a.image:
        with tempfile.TemporaryDirectory() as tmp:
            xex = pathlib.Path(tmp) / "default.xex"
            xex.write_bytes(blob)
            try:
                fields, imports = xexlib.load_image(xex)
                loaded = {"ok": True, "fields": fields, "imports": imports}
            except xexlib.XexError as e:
                loaded = {"ok": False, "error": str(e)}
        if loaded["ok"]:
            names = xexlib.export_tables()
            loaded["imports"] = [
                {"library": lib, "ordinal": o, "type": t, "slot": "0x%08X" % s,
                 "name": names.get((lib, o), ("?", ""))[0]}
                for lib, o, t, s in loaded["imports"]]

    if a.json:
        info["headers"] = [{"key": "0x%08X" % k, "name": n} for k, n, _ in info["headers"]]
        if loaded is not None:
            info["loader"] = loaded
        print(json.dumps(info, indent=1, sort_keys=True))
        return 0 if loaded is None or loaded["ok"] else 1

    print(label)
    for line in describe(info):
        print(line)
    if loaded is None:
        print("\n(run with --image to load it with the app's loader and name the imports)")
        return 0
    print("app loader (warden_xex.cc)")
    if not loaded["ok"]:
        print("  FAILED: %s" % loaded["error"])
        return 1
    f = loaded["fields"]
    print("  loaded            base %s, %s bytes, entry %s"
          % (f.get("base"), f.get("size"), f.get("entry")))
    by_lib = collections.defaultdict(list)
    for imp in loaded["imports"]:
        by_lib[imp["library"]].append(imp)
    unknown = 0
    for lib in sorted(by_lib):
        print("  %s: %d imports" % (lib, len(by_lib[lib])))
        for imp in sorted(by_lib[lib], key=lambda i: i["ordinal"]):
            unknown += imp["name"] == "?"
            print("    %04X %-4s %s" % (imp["ordinal"], imp["type"], imp["name"]))
    if unknown:
        print("  %d ordinals are not in Xenia's tables" % unknown)
    return 0


if __name__ == "__main__":
    sys.exit(main())
