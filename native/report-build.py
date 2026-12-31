"""Record artifact identity and observed validation separately from compilation."""
from datetime import datetime, timezone
from pathlib import Path
import hashlib
import json

ROOT = Path(__file__).resolve().parent
PROJECT = ROOT.parent
VERSION = json.loads((ROOT / "version.json").read_text(encoding="utf-8"))["version"]


def file_record(path):
    return {"file": path.name, "bytes": path.stat().st_size, "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}


def main():
    dist = PROJECT / "dist"
    binary = ROOT / f"stage-{VERSION}/stream-guard/stream-guard.dll"
    log_path = ROOT / "test-output/obs-smoke-current.log"
    log = log_path.read_text(encoding="utf-8-sig", errors="replace") if log_path.is_file() else ""
    current_attempt = log_path.is_file() and log_path.stat().st_mtime >= binary.stat().st_mtime
    blocked = current_attempt and ("4551" in log or "Application Control" in log)
    audio_report = ROOT / "test-output/obs-audio.json"
    passed = False
    if audio_report.is_file():
        result = json.loads(audio_report.read_text(encoding="utf-8"))
        passed = bool(result.get("checks_passed") and result.get("version") == VERSION
                      and result.get("plugin_sha256") == hashlib.sha256(binary.read_bytes()).hexdigest())
    artifacts = [file_record(path) for path in sorted(dist.glob(f"StreamGuard-OBS-{VERSION}-UNSIGNED-TEST*")) if path.is_file()]
    report = {
        "version": VERSION, "created_utc": datetime.now(timezone.utc).isoformat(),
        "release_status": "unsigned_test_build", "architecture": "Windows x64", "minimum_obs": 33,
        "layout": "plugin DLL beside data directory", "native_compile": "passed", "plugin": file_record(binary),
        "artifacts": artifacts, "installation_performed": False,
        "current_native_audio_test": "passed" if passed else "blocked_by_windows_application_control" if blocked else "not_verified",
        "windows_error": 4551 if blocked else None,
        "signing_workflow": "implemented_requires_a_trusted_publisher_certificate",
        "signing_executed": False, "windows_security_settings_changed": False,
        "user_obs_scenes_modified_during_tests": False,
        "runtime_features": {"per_source_languages": "compiled_not_runtime_verified", "exceptions": "compiled_not_runtime_verified",
                             "panic_hotkey": "compiled_not_runtime_verified", "clock_resync": "compiled_not_runtime_verified"},
    }
    destination = dist / f"BUILD-STATUS-{VERSION}.json"
    destination.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
