#!/usr/bin/env python3
"""
build_assess_apk.py - build the on-device assessment app (assess/) into a signed APK.

No Gradle and no NDK: the app is plain Java against the platform API, so the build is
the five classic steps, each a tool from either an Android SDK or the distribution:

  1. assets      tools/dai/assess_assets.py: Xenia's export names, the inherited
                 runtime's implemented imports, Xenia's licence
  2. resources   aapt: manifest + res + assets -> unsigned APK, and R.java
  3. compile     javac, Java 8 level, against the platform's android.jar
  4. dex         d8 (an SDK's build-tools) or dx (Ubuntu's dalvik-exchange)
  5. package     add classes.dex, zipalign, sign with apksigner, verify

Tools are found in $ANDROID_HOME (platforms/android-*/android.jar, the newest
build-tools) when it is set, else from Ubuntu's packages:

  sudo apt-get install aapt dalvik-exchange apksigner zipalign android-sdk-platform-23

The official SDK is preferred (newer platform, d8 instead of the retired dx):

  sdkmanager "platforms;android-36" "build-tools;36.1.0"
  ANDROID_HOME=<sdk> python3 tools/dai/build_assess_apk.py

The release APK is signed with APK Signature Scheme v3 only: apksigner leaves out v1/v2
when the minimum SDK is 28 or later, and every Android 13+ device verifies v3.

targetSdk stays 34 on purpose: on Android 16, apps targeting API 36 have their
orientation lock ignored on large screens, and this layout is landscape-only.

The app compiles against API 23 and runs on Android 13+ (minSdk 33): every newer
facility it uses (the hinge sensor, 120 Hz display modes) it reaches by constant or by
API 23 calls. Signed with the repository's committed debug key (app/debug.keystore,
password "android"), as upstream signs debug builds - fine for sideloading, not for a
store.

Usage:
  python3 tools/dai/build_assess_apk.py [--out build/assess]
"""
import argparse
import glob
import os
import pathlib
import re
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import assess_assets  # noqa: E402

ROOT = HERE.parent.parent
APP = ROOT / "assess" / "src" / "main"
KEYSTORE = ROOT / "app" / "debug.keystore"


def run(args, cwd=None):
    r = subprocess.run([str(a) for a in args], cwd=cwd, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stdout[-4000:] + r.stderr[-4000:])
        raise SystemExit("error: %s failed" % pathlib.Path(str(args[0])).name)
    return r.stdout


def find_tools():
    tools = {}
    sdk = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT")
    if sdk:
        jars = sorted(glob.glob(os.path.join(sdk, "platforms", "android-*", "android.jar")),
                      key=lambda p: int(re.search(r"android-(\d+)", p).group(1)))
        if jars:
            tools["android.jar"] = jars[-1]
        builds = sorted(glob.glob(os.path.join(sdk, "build-tools", "*")),
                        key=lambda p: [int(x) if x.isdigit() else 0
                                       for x in re.split(r"[.-]", os.path.basename(p))])
        if builds:
            bt = builds[-1]
            for name in ("aapt", "d8", "zipalign", "apksigner"):
                if os.path.exists(os.path.join(bt, name)):
                    tools[name] = os.path.join(bt, name)
    distro = {"aapt": shutil.which("aapt"), "dx": shutil.which("dalvik-exchange") or shutil.which("dx"),
              "zipalign": shutil.which("zipalign"), "apksigner": shutil.which("apksigner")}
    for k, v in distro.items():
        if v and k not in tools:
            tools[k] = v
    if "android.jar" not in tools:
        jars = sorted(glob.glob("/usr/lib/android-sdk/platforms/android-*/android.jar"))
        if jars:
            tools["android.jar"] = jars[-1]
    for k in ("javac", "keytool"):
        tools[k] = shutil.which(k)
    missing = [k for k in ("android.jar", "aapt", "zipalign", "apksigner", "javac")
               if not tools.get(k)]
    if not tools.get("d8") and not tools.get("dx"):
        missing.append("d8 or dx")
    if missing:
        raise SystemExit("error: missing " + ", ".join(missing) + "\n" + __doc__.split("Usage")[0])
    return tools


def version_name():
    m = re.search(r'android:versionName="([^"]+)"', (APP / "AndroidManifest.xml").read_text())
    return m.group(1) if m else "0"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", default=str(ROOT / "build" / "assess"))
    a = ap.parse_args()
    out = pathlib.Path(a.out)
    if out.exists():
        shutil.rmtree(out)
    gen, classes, assets = out / "gen", out / "classes", out / "assets"
    for d in (gen, classes, assets):
        d.mkdir(parents=True)
    t = find_tools()
    print("tools: android.jar %s; dexer %s" % (t["android.jar"], t.get("d8") or t.get("dx")))

    exports, implemented = assess_assets.generate(assets)
    print("1. assets: %d export names, %d implemented imports" % (exports, implemented))

    unsigned = out / "unsigned.apk"
    run([t["aapt"], "package", "-f", "-m", "-J", gen, "-M", APP / "AndroidManifest.xml",
         "-S", APP / "res", "-A", assets, "-I", t["android.jar"], "-F", unsigned])
    print("2. resources packaged")

    sources = sorted(str(p) for p in (APP / "java").rglob("*.java"))
    sources += sorted(str(p) for p in gen.rglob("*.java"))
    run([t["javac"], "-source", "8", "-target", "8", "-Xlint:-options", "-encoding", "UTF-8",
         "-bootclasspath", t["android.jar"], "-d", classes] + sources)
    print("3. compiled %d sources" % len(sources))

    dex_dir = out / "dex"
    dex_dir.mkdir()
    if t.get("d8"):
        class_files = [str(p) for p in classes.rglob("*.class")]
        run([t["d8"], "--min-api", "33", "--release", "--lib", t["android.jar"],
             "--output", dex_dir] + class_files)
    else:
        run([t["dx"], "--dex", "--min-sdk-version=26", "--output=%s" % (dex_dir / "classes.dex"),
             classes])
    print("4. dexed: %d bytes" % (dex_dir / "classes.dex").stat().st_size)

    run([t["aapt"], "add", unsigned.resolve(), "classes.dex"], cwd=dex_dir)
    aligned = out / "aligned.apk"
    run([t["zipalign"], "-f", "-p", "4", unsigned, aligned])
    final = out / ("dai-assess-%s-debug.apk" % version_name())
    run([t["apksigner"], "sign", "--ks", KEYSTORE, "--ks-pass", "pass:android",
         "--ks-key-alias", "androiddebugkey", "--key-pass", "pass:android",
         "--min-sdk-version", "33",
         "--out", final, aligned])
    run([t["apksigner"], "verify", "--min-sdk-version", "33", final])
    for f in (unsigned, aligned):
        f.unlink()
    print("5. signed and verified: %s (%d bytes)" % (final.relative_to(ROOT), final.stat().st_size))
    return 0


if __name__ == "__main__":
    sys.exit(main())
