# Dragon Age: Inquisition Recomp Android (assessment fork)

A fork of the Origins Android recomp port, assessing whether the Xbox 360 *Dragon Age:
Inquisition* can be ported the same way. **It is at step 0: it runs no game.** Start
with [`README.md`](README.md), then [`docs/DAI-PLAN.md`](docs/DAI-PLAN.md) (phases and
the next step), then [`docs/DAI-INVENTORY.md`](docs/DAI-INVENTORY.md).

Upstream's own CLAUDE.md, STATUS and RESUMING are in `docs/upstream-dao/`: they describe
the Origins port, its device and its owner's setup, and their standing instructions are
not this fork's except where repeated below.

## Rules

- **No game material in the repository, ever** - no disc images, executables, title
  updates, extracted data or recompiled code. Before every commit this prints nothing:
  `git diff --cached --name-only | grep -Ei '\.(iso|xex|xexp|erf|gda|tlk|sb|toc|cas|cat|apk|so)$|^TU_|^build/|^recomp/|^work/'`
- Tool outputs about a disc's *structure* (IDs, header fields, import names, file
  counts) are fine to commit under `docs/data/`.
- **Nothing public identifies anyone's private setup** (paths with account names, LAN
  addresses, device serials).
- No online functionality in the game runtime.
- Package ids are `dev.dairecompandroid.duo` / `prod.dairecompandroid.duo`; never reuse
  the Origins app's.
- Run `python3 tools/dai/test_dai_tools.py` after touching `tools/dai/` or
  `warden_xex.cc`.
- Bash heredocs mangle backslashes in C++ string literals: edit sources with an editor
  tool or a script file.
