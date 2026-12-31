# DA2 Mobile: what you need

DA2 Mobile runs the Xbox 360 *Dragon Age II* on an Android phone. The app contains no
game files and no game code: you bring your own disc, and the app makes the game's code
from it on the phone. Status: **alpha**, reported working on a Galaxy Z Fold5 (Snapdragon 8 Gen 2), a Xiaomi
with a Snapdragon 8 Elite Gen 5 and a Realme Neo 8 (Snapdragon 8 Gen 5). It needs a recent
Snapdragon (Adreno GPU); MediaTek, Tensor and other chips are untested and unlikely to run it well.

## The game version you need

| | |
|---|---|
| Game | *Dragon Age II*, **Xbox 360** (not the PC or PS3 release) |
| Disc | The USA disc, multi-language: English, French, German, Spanish, Italian, Polish, Russian (redump name `Dragon Age II (USA) (En,Fr,De,Es,It,Pl,Ru)`) |
| As | A disc image, `.iso` (about 7.8 GB), dumped from your own disc |
| Check | Title ID `4541090B`, media ID `14F3A730`, `default.xex` SHA-1 `f5970c78d37e254e00dd544647113b9b83ccb2af` |
| Title update | **Title Update 3** for that disc, recommended: Legacy and Mark of the Assassin need it (they ask for game version 1.02). The package for media `14F3A730` (`tu00000002_00000000`, 12,230,656 bytes; its `default.xexp` SHA-1 `f0df7992187e66e1c2eaa1e7c88babbb17b6d606`). Without it the game runs, minus those two DLC. |

Only this disc works for now. The game's code is translated from that exact
`default.xex`, so the Build step checks it and stops with "The disc's default.xex is not
the supported one" on any other release. A disc that reads as another game is refused when
you choose it.

## Downloadable content (optional)

The Xbox 360 DLC packages for *Dragon Age II* (title `4541090B`), as the files from a
console's `Content\0000000000000000\4541090B\00000002\` folder: Legacy, Mark of the
Assassin, The Exiled Prince, The Black Emporium and the item packs. In
**Downloadable content (Xbox 360 packages)**, choose the **folder** that holds them, unzipped.
Every package in it and in the folders under it is installed, including Title Update 3 if
it's there. Avatar items, profile files (`.gpd`) and other games' packages are skipped.

The Black Emporium is a package of its own (content ID beginning `CA8754F5`). A download's
"Promotional Content" folder usually holds only a profile file, which isn't DLC.

## Setting up

1. Install the APK and open it.
2. **Disc image (.iso)**: choose your DA2 disc image. Its 4,286 files (6.4 GB) are
   extracted into the app's storage, which takes a few minutes. Leave about 15 GB free:
   6.4 GB for the game, 2 GB for the DLC, and room to build.
3. **Downloadable content** (optional): choose the folder holding your DLC.
4. **Title update 3** (recommended): choose the title update package for your disc. Title
   update downloads often hold two packages, one per disc version: the app takes the one
   for media `14F3A730` and says so if you choose the other. Unzip it first.
5. **Build**: makes the game's code (`libda2game.so`, about 63 MB) from your disc. It
   happens once and takes 10 to 30 minutes (longer on low battery or when the phone is hot). Keep the phone charging.
6. **Launch Dragon Age II**.

Adding the title update after building shows **Build again**: the code is made once more
from the updated game.

The disc image itself isn't needed after step 2; you can delete it.

## Frame rate: 30 is the game's own cap

Dragon Age II on the Xbox 360 runs at 30 fps at most, and so does DA2 Mobile: a steady 30
(29.9 in the performance overlay) is the game at full speed, not a slowdown. Set **Frame
rate** to 60 and the game keeps its own 30. With frame generation on, the setting is what the
screen shows and the game runs at half of it: 60 gives the game's 30 plus a generated frame
after each, while 30 there means the game itself runs at only 15.
