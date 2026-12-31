"""Download only the two official, fixed Vosk small models."""
from pathlib import Path
import shutil
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parent
MODELS = {"ru": "vosk-model-small-ru-0.22", "en": "vosk-model-small-en-us-0.15"}


def download(report=print):
    root = ROOT / "models"
    root.mkdir(exist_ok=True)
    for name in MODELS.values():
        target = root / name
        if (target / "am" / "final.mdl").is_file():
            report(f"Already installed: {name}")
            continue
        report(f"Downloading {name} from alphacephei.com ...")
        with tempfile.TemporaryDirectory(dir=root) as temporary:
            stage = Path(temporary)
            archive = stage / "model.zip"
            url = f"https://alphacephei.com/vosk/models/{name}.zip"
            with urllib.request.urlopen(url, timeout=90) as response, archive.open("wb") as out:
                total = 0
                while data := response.read(1024 * 1024):
                    total += len(data)
                    if total > 200 * 1024 * 1024:
                        raise ValueError("Unexpected model archive size")
                    out.write(data)
            with zipfile.ZipFile(archive) as package:
                if sum(item.file_size for item in package.infolist()) > 400 * 1024 * 1024:
                    raise ValueError("Unexpected unpacked model size")
                for item in package.infolist():
                    destination = (stage / item.filename).resolve()
                    if not destination.is_relative_to(stage.resolve()):
                        raise ValueError("Unsafe archive path")
                package.extractall(stage)
            unpacked = stage / name
            if not (unpacked / "am" / "final.mdl").is_file():
                raise ValueError("Downloaded model is incomplete")
            if target.exists():
                raise RuntimeError(f"Incomplete model folder: {target}. Rename it and retry.")
            shutil.move(str(unpacked), str(target))
        report(f"Installed: {name}")


if __name__ == "__main__":
    download()
