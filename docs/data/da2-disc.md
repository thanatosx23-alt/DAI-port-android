# Dragon Age II (Xbox 360): disc and DLC structure

Structure only (IDs, sizes, counts); no game material. Read 2026-12-19 with
`tools/dao_iso.py` and the STFS reader.

## Disc (USA, En/Fr/De/Es/It/Pl/Ru)

- Image 7,838,695,424 bytes, XGD2, game partition at 0xFD90000.
- `default.xex`: 14,397,440 bytes, SHA-1 f5970c78d37e254e00dd544647113b9b83ccb2af,
  media ID 14F3A730, title ID 4541090B, version 0.0.0.2 (base 0.0.0.2), disc 1 of 1,
  17 optional headers.
- It is the only executable: DA2 is a single-module title (Inquisition has four).
- Root: `$SystemUpdate/`, `addins/` (`da2_pro_col/`, `da2_pro_fut_c/`), `default.xex`,
  `fingerprint`, `nxeart`, `splash.dds`, `modules/campaign_base/`, `packages/core/`.
- Game partition: 4,286 files, 6,429,299,270 bytes.

## Xbox 360 DLC (all title 4541090B)

| Package | Type | Files | Size |
|---|---|---|---|
| Legacy | 00000002 | 1,216 | 744.8 MB |
| Mark of the Assassin | 00000002 | 2,339 | 1.11 GB |
| The Exiled Prince | 00000002 | 176 | 51.5 MB |
| The Black Emporium | 00000002 | 131 | 18.4 MB |
| All-Class Item Pack | 00000002 | 159 | 13.8 MB |
| Item Pack II | 00000002 | 165 | 21.1 MB |
| Avatar items (21 packages) | 00009000 | | |

The promotional-content entry is a profile GPD, not a content package.
