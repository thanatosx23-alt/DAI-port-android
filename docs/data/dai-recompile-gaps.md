# DAI: what XenonRecomp could not translate (first recompile)

The first full run of `tools/dai/recomp_setup.py recompile` (2026-12-06, XenonRecomp at
ddd128b with DAORecomp's and this repo's patches, before the Phase 1 instruction group in
`tools/patch_xenonrecomp.py`). All four modules recompiled; the counts below are the
"Unrecognized instruction" sites per mnemonic. Instruction names and counts only: no
code from the game is here.

| Module | Output | Unrecognized sites |
|---|---|---|
| DA3.Main | 763 .cpp, ~436 MB | 2,511 |
| DA3.Splash | 36 .cpp, ~66.5 MB | 4,702 |
| Default | clean | 0 |
| Engine.BuildInfo | clean | 0 |

The six register save/restore helpers that `config` could not find in Default and
Engine.BuildInfo (fpr and vmx) are not referenced by either module.

## DA3.Main

| Mnemonic | Sites | Mnemonic | Sites |
|---|---|---|---|
| vsububm | 524 | vminsw | 10 |
| vsl | 515 | vminub | 10 |
| vandc | 305 | vslh | 9 |
| vslo | 281 | vpkuwus128 | 7 |
| vcmpgtuw. | 257 | vminuh | 6 |
| vslo128 | 186 | vctuxs | 5 |
| vsubuwm | 92 | vrfip128 | 5 |
| vsrb | 80 | mulhdu | 3 |
| vcmpgtuw | 39 | vcmpequh | 3 |
| vmaxub | 24 | vcmpequh. | 3 |
| vspltish | 23 | vpkuhus128 | 3 |
| vsro128 | 22 | ldux | 2 |
| vmaxuh | 18 | vcmpgtsw. | 2 |
| vsrh | 16 | vsubuws | 2 |
| vnor | 15 | lhaux | 1 |
| vrlw128 | 14 | rldcr | 1 |
| vsro | 13 | vpkshss128 | 1 |
| vcmpgtsw | 12 | vpkswus128 | 1 |
| | | vrfip | 1 |

Other warnings: 55 `vpkd3d128` float16_4 packs with an unexpected pack/shift field
(first at 83D75128); one `rlwimi.` whose record bit produced no compare (848361B0); one
run of undecodable words, 8495C900 to 8495C928 (data).

## DA3.Splash

| Mnemonic | Sites | Mnemonic | Sites |
|---|---|---|---|
| vslh | 2,420 | vrlh | 18 |
| vsrah | 1,024 | vavguh | 16 |
| vspltish | 609 | vcmpequh | 16 |
| vmaxsh | 265 | vpkswus128 | 12 |
| vminsh | 92 | vsrh | 12 |
| vcmpgtsh | 58 | vcmpequh. | 8 |
| vcmpgtsw. | 48 | vsububm | 7 |
| vaddsbs | 26 | vpkshss | 6 |
| vcmpgtsh. | 24 | vpkuhus128 | 6 |
| ldux | 22 | vsrab | 6 |
| | | cror | 2 |
| | | crorc | 2 |
| | | mulhd | 2 |
| | | vpkshss128 | 1 |

Other warnings: 36 `vcmpgtuh.` whose record bit set no CR6 (89013808 to 89024C48); one
run of undecodable words, 8903F38C to 8903F3B4 (data).

## Engine.BuildInfo

One run of undecodable words, 8B014740 to 8B014768 (data, as the "EVH" words
`45564800` in the other modules).

## What was done about it

`tools/patch_xenonrecomp.py`'s "DAI Phase 1 instructions" group adds every mnemonic in
the two tables above, and the CR6 result of the record forms of `vcmpgtub.` and
`vcmpgtuh.`. The `vpkd3d128` float16_4 and `rlwimi.` warnings are still open.

## After the group (second recompile, 2026-12-06)

All four modules recompiled with no unrecognized instruction left.

| Module | .cpp | Size | Unrecognized | RC-bit warnings | float16_4 warnings |
|---|---|---|---|---|---|
| DA3.Main | 763 | ~431 MB | 0 (was 2,511) | 1 (`rlwimi.` at 848361B0) | 55 |
| DA3.Splash | 36 | ~68 MB | 0 (was 4,702) | 0 (was 36) | 0 |
| Default | 3 | ~1.1 MB | 0 | 0 | 0 |
| Engine.BuildInfo | 2 | ~0.4 MB | 0 | 0 | 0 |

The second part of the group, "DAI Phase 1 float16_4 and rlwimi.", takes the last two:
`vpkd3d128` float16_4 now takes any pack (1 to 3) and shift (0 to 3) by Xenia's permute
table (upstream handled pack 2 with shifts 0 to 2 only, and gives the same words there),
and `rlwimi.` sets CR0. The half conversion is still upstream's.

Default and Engine.BuildInfo have no floating-point or vector instructions at all, so
the six fpr/vmx save and restore helpers are absent from them, not missed.

## Third recompile (2026-12-06, both parts of the group)

All four modules: 0 unrecognized, 0 RC-bit and 0 `vpkd3d128` warnings. The 55 float16_4
sites were all pack 3, shift 0 (DA3.Main's other 120 type-5 sites: pack 2, shift 2 x109
and pack 2, shift 0 x11). Left in the logs: the undecodable data runs above, and the six
absent helpers of Default and Engine.BuildInfo.

## arm64 compile (2026-12-06)

`recomp_setup.py compile --target arm64-win` (clang-cl 23.1.7 for aarch64-pc-windows-msvc,
-O2, compile only): every file of all four modules compiled, no error and no warning.

| Module | Files | Objects | Wall time (12 jobs) |
|---|---|---|---|
| DA3.Main | 763 | 174.7 MB | ~5 min |
| DA3.Splash | 36 | 16.3 MB | < 1 min |
| Default | 3 | 0.4 MB | 3 s with BuildInfo |
| Engine.BuildInfo | 2 | 0.1 MB | |

## Android compile (2026-12-06)

`recomp_setup.py compile --target android` (NDK r28c, aarch64-linux-android33-clang++,
-O2, compile only): every file of all four modules compiled, no error and no warning.

| Module | Files | Objects | Wall time (12 jobs) |
|---|---|---|---|
| DA3.Main | 763 | 151.1 MB | 6.4 min |
| DA3.Splash | 36 | 15.1 MB | 0.6 min |
| Default | 3 | 0.3 MB | 6 s with BuildInfo |
| Engine.BuildInfo | 2 | 0.1 MB | |
