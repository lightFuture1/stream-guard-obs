from pathlib import Path
import urllib.request
import zipfile

root = Path(__file__).resolve().parent / "tools"
root.mkdir(exist_ok=True)
archive = root / "nsis-3.13.zip"
if not archive.is_file():
    request = urllib.request.Request("https://sourceforge.net/projects/nsis/files/NSIS%203/3.13/nsis-3.13.zip/download",
                                     headers={"User-Agent": "StreamGuard-build/0.2"})
    with urllib.request.urlopen(request, timeout=60) as response:
        archive.write_bytes(response.read())
with zipfile.ZipFile(archive) as package:
    for item in package.infolist():
        if not (root / item.filename).resolve().is_relative_to(root.resolve()):
            raise RuntimeError("Invalid NSIS archive path")
    package.extractall(root)
print("NSIS compiler:", next(root.rglob("makensis.exe")))
