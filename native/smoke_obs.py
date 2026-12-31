"""Load the real plugin in the installed OBS core, without opening user scenes."""
from pathlib import Path
import argparse
import ctypes as C
import json
import os
import time

ROOT = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--obs", type=Path, default=Path.home() / "AppData/Local/Programs/OBS Studio")
    parser.add_argument("--audio", action="store_true", help="Run paced synthetic speech through the actual OBS filter chain")
    args = parser.parse_args()
    obs_bin = args.obs / "bin/64bit"
    version = json.loads((ROOT / "version.json").read_text(encoding="utf-8"))["version"]
    plugin = ROOT / f"stage-{version}/stream-guard"
    handles = [os.add_dll_directory(str(obs_bin)), os.add_dll_directory(str(plugin))]
    obs = C.CDLL(str(obs_bin / "obs.dll"))

    def api(name, result, *arguments):
        function = getattr(obs, name)
        function.restype = result
        function.argtypes = arguments
        return function

    class AudioInfo(C.Structure):
        _fields_ = [("samples_per_sec", C.c_uint32), ("speakers", C.c_int)]

    startup = api("obs_startup", C.c_bool, C.c_char_p, C.c_char_p, C.c_void_p)
    shutdown = api("obs_shutdown", None)
    reset_audio = api("obs_reset_audio", C.c_bool, C.POINTER(AudioInfo))
    open_module = api("obs_open_module", C.c_int, C.POINTER(C.c_void_p), C.c_char_p, C.c_char_p)
    init_module = api("obs_init_module", C.c_bool, C.c_void_p)
    create = api("obs_source_create_private", C.c_void_p, C.c_char_p, C.c_char_p, C.c_void_p)
    release = api("obs_source_release", None, C.c_void_p)
    properties = api("obs_source_properties", C.c_void_p, C.c_void_p)
    first = api("obs_properties_first", C.c_void_p, C.c_void_p)
    next_property = api("obs_property_next", C.c_bool, C.POINTER(C.c_void_p))
    prop_name = api("obs_property_name", C.c_char_p, C.c_void_p)
    prop_description = api("obs_property_description", C.c_char_p, C.c_void_p)
    destroy_properties = api("obs_properties_destroy", None, C.c_void_p)
    config = ROOT / "test-output/obs-config"
    config.mkdir(parents=True, exist_ok=True)
    assert startup(b"en-US", str(config).encode(), None), "obs_startup failed"
    source = None
    try:
        assert reset_audio(C.byref(AudioInfo(48000, 2))), "OBS audio initialization failed"
        module = C.c_void_p()
        code = open_module(C.byref(module), str(plugin / "stream-guard.dll").encode(),
                           str(plugin / "data").encode())
        assert code == 0, f"obs_open_module returned {code}"
        assert init_module(module), "obs_init_module failed"
        source = create(b"stream_guard_audio_filter_v2", b"Stream Guard isolated smoke test", None)
        assert source, "OBS could not create the registered filter"
        status = ""
        for _ in range(60):
            props = properties(source)
            item = C.c_void_p(first(props))
            while item.value:
                if prop_name(item) == b"status":
                    status = prop_description(item).decode()
                next_property(C.byref(item))
            destroy_properties(props)
            if status.startswith(("ACTIVE", "WARMUP", "MUTED")):
                break
            time.sleep(0.2)
        assert status.startswith(("ACTIVE", "WARMUP")), status
        report = {"obs": str(args.obs), "loaded": True, "filter_created": True, "status": status,
                  "user_scenes_modified": False, "microphone_captured": False}
        (ROOT / "test-output/obs-smoke.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(json.dumps(report, indent=2))
        if args.audio:
            from test_obs_audio import run_audio_tests
            run_audio_tests(api, ROOT, create, release, properties, first, next_property,
                            prop_name, prop_description, destroy_properties)
    except Exception as error:
        report = {"version": version, "loaded": False, "error": str(error),
                  "user_scenes_modified": False, "microphone_captured": False}
        (ROOT / "test-output/obs-smoke.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        raise
    finally:
        if source:
            release(source)
        shutdown()
        for handle in handles:
            handle.close()


if __name__ == "__main__":
    main()
