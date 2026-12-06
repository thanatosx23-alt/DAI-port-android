# DAI Assess: the on-device assessment app

Step 0 of [`docs/DAI-PLAN.md`](../docs/DAI-PLAN.md), on the phone: pick your own
Dragon Age: Inquisition disc images and the app reports what is on them, whether the
executable can be read, and how much of what it imports the inherited runtime already
implements. **It does not run the game.**

Package `dev.dairecompandroid.assess`, Android 13+, no permissions (no internet, no
storage permission: it reads only the documents you pick). About 90 KB.

## Pages

| Page | Shows |
|---|---|
| Discs | Each disc image you added, its state and progress; analyse, stop, remove. |
| Overview | Files and data size, file types by size (chart), the engine layout the types suggest, the largest files, and each content package under `Content/` (an install disc's data): its header (format, content type, title, name) and, for STFS packages, what it holds. |
| Executable | One chip per game executable (launcher, title modules; the console's `$SystemUpdate` is counted, not listed). Title and media ID, version, disc number, image base/entry/size, TLS, encryption and compression, the XDK libraries it was built with, its import libraries, whether the loader read it, and its functions: the `.pdata` count, the code they span, and the call targets outside them (for the launcher and modules, also the whole game's total). |
| Imports | For the whole game (launcher and modules, each import once) or one executable: implemented vs missing (ring chart), missing by subsystem (bars), every missing import by name. |
| Report | The whole assessment as Markdown, to share or save (e.g. to commit under `docs/data/`). |

## Made for the Galaxy Z Fold 5's inner screen, in landscape

- **Flat:** navigation rail on the left, content in the middle, and the four actions
  (Add disc, Analyse, Share, Save) in a column on the right edge, with Analyse lowest,
  under the right thumb. Targets are 84-96 dp tall.
- **Half folded (Flex mode):** read from the hinge-angle sensor. In landscape the
  hinge crosses the middle of the screen, so the content moves to the top half and a
  control deck (large page tabs and actions) fills the bottom half. Nothing is drawn
  across the crease.
- **Cover screen:** icon-only rails and smaller type, so it still works folded.
- **Folding and unfolding** never restart the app or interrupt an analysis.
- **120 Hz:** asks for the screen's fastest display mode.
- **Dark, near-black surfaces** for the OLED panels; charts and icons are drawn in code,
  so they stay sharp at every size.
- **Controllers and keyboards:** D-pad or arrow keys move focus (every control draws a
  focus ring), L1/R1 or Page Up/Down change page, X adds a disc, Y analyses or stops,
  Start shares the report, Select saves it, keys 1-5 jump to a page.
- **Snapdragon 8 Gen 2:** two analysis threads, so two discs are read on two of the large
  cores at once; one LZX decode cannot be split across cores, so more threads would only
  compete for storage.

## Build

```bash
# preferred: the official Android SDK (platform 36, build-tools 36.1.0; d8 dexer)
export ANDROID_HOME=/path/to/android-sdk
# or Ubuntu/Debian's packaged tools (API 23 platform, dx dexer)
sudo apt-get install aapt dalvik-exchange apksigner zipalign android-sdk-platform-23
# the XenonRecomp checkout the export names come from (see the top README)
python3 tools/dai/build_assess_apk.py      # -> build/assess/dai-assess-<version>-debug.apk
adb install -r build/assess/dai-assess-0.4.0-debug.apk
```

Signed with the repository's committed debug key (`app/debug.keystore`), as upstream signs
its debug builds: fine for sideloading. APK Signature Scheme v3 (all Android 13+ devices
verify it). `targetSdkVersion` stays 34: Android 16 ignores the landscape lock of apps that
target 36 on large screens such as the Fold's inner one.

## How it is tested

`assess/src/main/java/.../core/` is plain Java with no Android imports: disc reader
(XDVDFS), XEX2 parser, AES, SHA-1 block chain, an LZX decoder, the import catalogue and the
report. `python3 tools/dai/test_dai_tools.py` (test `JavaCore`) runs it on the desktop JVM
against synthetic executables and discs, and requires it to produce the same bytes as
libmspack (through the app's native loader) for every case, including Huffman-coded LZX
streams made by `tools/dai/lzx_encode.py` that cover every block type, the repeat offsets,
window wrap-around and E8 translation.

The Android UI (`MainActivity`, `Model`, `Widgets`, `Ui`, `Icons`) has been compiled
and packaged, but **not run on a device or emulator yet**. Please report what you see on
the Fold.
