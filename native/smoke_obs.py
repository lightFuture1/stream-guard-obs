"""Load the real plugin in the installed OBS core, without opening user scenes."""
from pathlib import Path
import argparse
import ctypes as C
import json
import os
import time

ROOT = Path(__file__).resolve().parent
FILTER_ID = b"stream_guard_audio_filter_v2"


def check_source_filters(api, obs_root, open_module, init_module, create, release):
    """Use the filter registry and real WASAPI source types without capturing a device."""
    enumerate_filter = api("obs_enum_filter_types", C.c_bool, C.c_size_t, C.POINTER(C.c_char_p))
    type_id = C.c_char_p()
    index = 0
    while enumerate_filter(index, C.byref(type_id)) and type_id.value != FILTER_ID:
        index += 1
    assert type_id.value == FILTER_ID, "Stream Guard is missing from OBS's filter list"
    flags = api("obs_get_source_output_flags", C.c_uint32, C.c_char_p)(FILTER_ID)
    audio, video, deprecated, disabled = 1 << 1, 1, 1 << 8, 1 << 10
    assert flags & audio and not flags & (video | deprecated | disabled), f"Unexpected menu flags {flags:#x}"
    label = api("obs_source_get_display_name", C.c_char_p, C.c_char_p)(FILTER_ID)
    assert label and b"Stream Guard" in label, "Missing filter menu label"

    module = C.c_void_p()
    driver = obs_root / "core/win-wasapi/win-wasapi.dll"
    data = driver.parent / "data"
    assert open_module(C.byref(module), str(driver).encode(), str(data).encode()) == 0
    assert init_module(module), "WASAPI source registration failed"
    add = api("obs_source_filter_add", None, C.c_void_p, C.c_void_p)
    remove = api("obs_source_filter_remove", None, C.c_void_p, C.c_void_p)
    parent = api("obs_filter_get_parent", C.c_void_p, C.c_void_p)
    lookup = api("obs_source_get_filter_by_name", C.c_void_p, C.c_void_p, C.c_char_p)
    settings = api("obs_data_create", C.c_void_p)()
    api("obs_data_set_string", None, C.c_void_p, C.c_char_p, C.c_char_p)(
        settings, b"device_id", b"stream-guard-test-absent-endpoint"
    )
    tested = []
    try:
        for kind in (b"wasapi_input_capture", b"wasapi_output_capture"):
            source = create(kind, b"Unconnected WASAPI test source", settings)
            assert source, kind
            try:
                filt = create(FILTER_ID, label, None)
                assert filt, "Could not instantiate filter selected by name"
                try:
                    add(source, filt)
                    found = lookup(source, label)
                    try:
                        assert found == filt and parent(filt) == source, kind
                    finally:
                        if found:
                            release(found)
                        remove(source, filt)
                finally:
                    release(filt)
            finally:
                release(source)
            tested.append(kind.decode())
    finally:
        api("obs_data_release", None, C.c_void_p)(settings)
    return {"menu_label": label.decode(), "attached_to": tested}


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
        source = create(FILTER_ID, b"Stream Guard isolated smoke test", None)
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
        report.update(check_source_filters(api, args.obs, open_module, init_module, create, release))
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
