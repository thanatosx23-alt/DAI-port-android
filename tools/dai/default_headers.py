#!/usr/bin/env python3
"""
default_headers.py - default.xex's three generated headers, for building the APK where
the recompile was not run (docs/DAI-PLAN.md, Phase 3).

The runtime (libwarden.so) is built against work/dai/ppc/Default's headers
(tools/gen_cmake_sources.py). Without the player's executable they are rebuilt here
from what is committed: the image layout (Default's ppc_config.h as XenonRecomp wrote
it on the PC, 2026-12-14: disc structure), XenonUtils' ppc_context.h as
tools/patch_xenonrecomp.py leaves it, and the import names in docs/data/dai-imports.txt.
No translated function is declared: the runtime names none of Default's.

    python3 tools/patch_xenonrecomp.py first (the context header's patches), then
    python3 tools/dai/default_headers.py
"""
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "work" / "dai" / "ppc" / "Default"
CONTEXT = ROOT / "third_party" / "XenonRecomp" / "XenonUtils" / "ppc_context.h"
NAMES = ROOT / "docs" / "data" / "dai-imports.txt"

CONFIG = """#pragma once
#ifndef PPC_CONFIG_H_INCLUDED
#define PPC_CONFIG_H_INCLUDED


#define PPC_IMAGE_BASE 0x82000000ull
#define PPC_IMAGE_SIZE 0xA0000ull
#define PPC_CODE_BASE 0x82010000ull
#define PPC_CODE_SIZE 0xE260ull

#ifdef PPC_INCLUDE_DETAIL
#include "ppc_detail.h"
#endif

#endif
"""


def main():
    if (OUT / "ppc_recomp.0.cpp").is_file():
        print("%s holds a real recompile; left as it is" % OUT)
        return 0
    context = CONTEXT.read_text()
    if "PPCReserve" not in context:
        raise SystemExit("error: %s is not patched (python3 tools/patch_xenonrecomp.py)" % CONTEXT)
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "ppc_config.h").write_text(CONFIG, newline="\n")
    # As XenonRecomp writes its copy: config first, the module's own table name.
    context = context.replace("extern PPCFuncMapping PPCFuncMappings[];",
                              "extern PPCFuncMapping PPCFuncMappings_Default[];")
    (OUT / "ppc_context.h").write_text('#pragma once\n#include "ppc_config.h"\n\n' + context,
                                       newline="\n")
    names = [l.strip() for l in NAMES.read_text().splitlines()
             if l.strip() and not l.startswith("#")]
    (OUT / "ppc_recomp_shared.h").write_text(
        '#pragma once\n\n#include "ppc_config.h"\n#include "ppc_context.h"\n\n' +
        "".join("PPC_EXTERN_FUNC(__imp__%s);\n" % n for n in names), newline="\n")
    print("wrote %s: ppc_config.h, ppc_context.h, ppc_recomp_shared.h (%d imports)"
          % (OUT.relative_to(ROOT), len(names)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
