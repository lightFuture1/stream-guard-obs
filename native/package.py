"""Assemble the offline installer payload and matching source archive."""
from pathlib import Path
import argparse
import json
import shutil
import zipfile

ROOT = Path(__file__).resolve().parent
PROJECT = ROOT.parent
VERSION = json.loads((ROOT / "version.json").read_text(encoding="utf-8"))
PLUGIN = ROOT / f"stage-{VERSION['version']}/stream-guard"
DATA = PLUGIN / "data"
DIST = PROJECT / "dist"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--no-test-zip", action="store_true", help="Publisher workflow: do not label a signed payload as an unsigned test ZIP")
    args = parser.parse_args()
    DIST.mkdir(exist_ok=True)
    shutil.copyfile(ROOT / "PLUGIN-QUICKSTART.txt", DATA / "START-HERE.txt")
    shutil.copyfile(PROJECT / "PLUGIN-README.md", DATA / "README.md")
    for name in ("GCC-COPYING3", "GCC-RUNTIME-EXCEPTION", "winpthreads-COPYING"):
        shutil.copyfile(ROOT / "vendor" / name, DATA / "licenses" / name)
    shutil.copyfile(PROJECT / "obs-video-delay.lua", DATA / "obs-video-delay.lua")
    # Native routing does not require the cable instructions from the legacy app.
    (DATA / "OBS-SETUP.txt").write_text(
        f"NATIVE OBS FILTER v{VERSION['version']}\n\n" + (ROOT / "PLUGIN-QUICKSTART.txt").read_text(encoding="utf-8") +
        "\nFor the optional video-delay Lua helper: put all visuals in a nested scene, "
        "load obs-video-delay.lua via Tools > Scripts, select that scene and 5000 ms, "
        "then Apply. This helper changes only the chosen scene.\n", encoding="utf-8")
    shutil.copyfile(ROOT / "tools/nsis-3.13/COPYING", DATA / "licenses/NSIS-COPYING.txt")
    (DATA / "licenses/THIRD-PARTY-NOTICES.txt").write_text(
        "Stream Guard original native source: GPL-2.0-or-later, distributed in source.zip.\n"
        "OBS API headers: OBS Project, GPL-2.0-or-later, OBS-GPL-2.0.txt.\n"
        "Vosk API and the two small speech models: Alpha Cephei, Apache-2.0; vosk-LICENSE.\n"
        "https://github.com/alphacep/vosk-api/tree/v0.3.45\n"
        "https://alphacephei.com/vosk/models\n"
        "Bundled libgcc/libstdc++: GCC Project, GPL-3.0 with GCC Runtime Library Exception.\n"
        "https://gcc.gnu.org/onlinedocs/libstdc++/manual/license.html\n"
        "Bundled libwinpthread: mingw-w64 contributors, MIT/BSD; upstream licensing:\n"
        "https://github.com/mingw-w64/mingw-w64/tree/master/mingw-w64-libraries/winpthreads\n"
        "nlohmann/json 3.11.3: Niels Lohmann and contributors, MIT; json-LICENSE.MIT.\n"
        "Selected vocabulary adapted from Shutterstock/LDNOOBW, CC BY 4.0;\n"
        "wordlist-LICENSE and presets/SOURCES.md describe attribution and modifications.\n"
        "NSIS installer stub: NSIS contributors; NSIS-COPYING.txt.\n", encoding="utf-8")
    # Build-only import libraries are never distributed as runtime files.
    for extension in ("lib", "exp"):
        artifact = PLUGIN / f"stream-guard.{extension}"
        if artifact.is_file():
            artifact.unlink()
    source_files = [*ROOT.joinpath("src").glob("*")]
    for extension in ("*.py", "*.ps1", "*.nsi", "*.nsh", "*.json", "*.txt"):
        source_files.extend(ROOT.glob(extension))
    source_files.extend(PROJECT / name for name in (
        "PLUGIN-README.md", "README.md", "LICENSE", "download_models.py", "obs-video-delay.lua",
        "tests/make_speech.ps1", "tests/test_native_distribution.py",
    ))
    source_files.extend((ROOT / "locale").glob("*.ini"))
    source_files += [path for path in (ROOT / "vendor").rglob("*") if path.is_file()]
    source_files += [path for path in (PROJECT / "presets").rglob("*") if path.is_file()]
    source_files = sorted(set(source_files))
    with zipfile.ZipFile(DATA / "source.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        for path in source_files:
            archive.write(path, path.relative_to(PROJECT))
    manifest = []
    for path in sorted(PLUGIN.rglob("*")):
        if path.is_file():
            manifest.append({"path": path.relative_to(PLUGIN).as_posix(), "bytes": path.stat().st_size})
    (DIST / "payload-manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    if not args.no_test_zip:
        with zipfile.ZipFile(DIST / f"StreamGuard-OBS-{VERSION['version']}-UNSIGNED-TEST.zip", "w",
                             zipfile.ZIP_DEFLATED, compresslevel=3) as archive:
            for path in sorted(PLUGIN.rglob("*")):
                if path.is_file():
                    archive.write(path, path.relative_to(PLUGIN.parent))
    print(f"Offline payload: {len(manifest)} files, {sum(item['bytes'] for item in manifest) / 1024**2:.1f} MiB")


if __name__ == "__main__":
    main()
