#!/usr/bin/env python3
"""Regenerates the "Import gap, now" table in docs/data/dai-xex-data.md.

Reads the assessment report kept in that file (the imports the inherited runtime lacked),
and counts one as implemented when app/src/main/cpp has a PPC_FUNC(__imp__<name>) for it,
or, for a variable, an entry in warden_kernel_variables.cc. Run it after implementing
imports; it rewrites only the table and the count above it.
"""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[2]
DOC = ROOT / "docs" / "data" / "dai-xex-data.md"
CPP = ROOT / "app" / "src" / "main" / "cpp"


def main():
    doc = DOC.read_text()
    source = "\n".join(p.read_text(errors="replace") for p in sorted(CPP.glob("*.cc")))
    functions = set(re.findall(r"PPC_FUNC\(__imp__(\w+)\)", source))
    variables = set(re.findall(r'\{k\w+, \{"(\w+)"', (CPP / "warden_kernel_variables.cc").read_text()))

    gap = doc.split("**Import gap:**")[1].split("#### `Default.xex`")[0]
    order, stats, current = [], {}, None
    for line in gap.splitlines():
        m = re.match(r"##### (.+?) \((\d+)\)", line)
        if m:
            current = m.group(1)
            order.append(current)
            stats[current] = [0, 0, []]
            continue
        m = re.match(r"- `(\w+)` \((\S+) (\w+)(, variable)?\)", line)
        if m:
            name = m.group(1)
            done = name in (variables if m.group(4) else functions)
            stats[current][0] += 1
            stats[current][1] += done
            if not done:
                stats[current][2].append(name)

    total = sum(s[0] for s in stats.values())
    done = sum(s[1] for s in stats.values())
    rows = ["| subsystem | missing then | implemented | still missing |", "|---|---:|---:|---|"]
    for name in order:
        count, implemented, left = stats[name]
        if name.startswith("Network"):
            listed = "all network: answered as unplugged, not implemented (no online functionality)"
        else:
            listed = ", ".join("`%s`" % x for x in left) or "-"
        rows.append("| %s | %d | %d | %s |" % (name, count, implemented, listed))

    doc = re.sub(r"\*\*\d+ of \d+\*\*", "**%d of %d**" % (done, total), doc, count=1)
    doc = re.sub(r"\| subsystem \| missing then \|.*?\n\n", "\n".join(rows) + "\n\n", doc,
                 count=1, flags=re.S)
    DOC.write_text(doc)
    print("%d of %d implemented" % (done, total))


if __name__ == "__main__":
    main()
