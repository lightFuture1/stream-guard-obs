"""Exercise the installed OBS core's real audio-source/filter/capture chain."""
import ctypes as C
import json
import hashlib
import time
import wave

import numpy as np
from scipy.signal import resample_poly
from math import gcd

# Keep callback trampolines alive until the OBS context has shut down.
CALLBACKS = []


def run_audio_tests(api, root, create, release, properties, first, next_property,
                    prop_name, prop_description, destroy_properties):
    class Prefix(C.Structure):
        _fields_ = [("id", C.c_char_p), ("type", C.c_int), ("flags", C.c_uint32),
                    ("get_name", C.c_void_p), ("create", C.c_void_p), ("destroy", C.c_void_p)]

    class SourceAudio(C.Structure):
        _fields_ = [("data", C.c_void_p * 8), ("frames", C.c_uint32), ("speakers", C.c_int),
                    ("format", C.c_int), ("rate", C.c_uint32), ("timestamp", C.c_uint64)]

    class AudioData(C.Structure):
        _fields_ = [("data", C.c_void_p * 8), ("frames", C.c_uint32), ("timestamp", C.c_uint64)]

    name = C.create_string_buffer(b"Synthetic speech source (no microphone)")
    get_name = C.CFUNCTYPE(C.c_void_p, C.c_void_p)(lambda data: C.addressof(name))
    source_create = C.CFUNCTYPE(C.c_void_p, C.c_void_p, C.c_void_p)(lambda settings, source: 1)
    source_destroy = C.CFUNCTYPE(None, C.c_void_p)(lambda data: None)
    CALLBACKS.extend([name, get_name, source_create, source_destroy])
    prefix = Prefix(b"stream_guard_synthetic_input", 0, 2,
                    C.cast(get_name, C.c_void_p), C.cast(source_create, C.c_void_p), C.cast(source_destroy, C.c_void_p))
    api("obs_register_source_s", None, C.c_void_p, C.c_size_t)(C.byref(prefix), C.sizeof(prefix))
    output_audio = api("obs_source_output_audio", None, C.c_void_p, C.POINTER(SourceAudio))
    add_filter = api("obs_source_filter_add", None, C.c_void_p, C.c_void_p)
    remove_filter = api("obs_source_filter_remove", None, C.c_void_p, C.c_void_p)
    data_create = api("obs_data_create", C.c_void_p)
    data_release = api("obs_data_release", None, C.c_void_p)
    set_bool = api("obs_data_set_bool", None, C.c_void_p, C.c_char_p, C.c_bool)
    update_source = api("obs_source_update", None, C.c_void_p, C.c_void_p)
    clock = api("os_gettime_ns", C.c_uint64)
    capture_type = C.CFUNCTYPE(None, C.c_void_p, C.c_void_p, C.POINTER(AudioData), C.c_bool)
    add_capture = api("obs_source_add_audio_capture_callback", None, C.c_void_p, capture_type, C.c_void_p)
    remove_capture = api("obs_source_remove_audio_capture_callback", None, C.c_void_p, capture_type, C.c_void_p)
    captured = [[], []]

    def capture(parameter, source, pointer, muted):
        index = parameter - 1
        data = pointer.contents
        if data.frames:
            channels = [np.frombuffer(C.string_at(data.data[channel], data.frames * 4), dtype="<f4").copy()
                        for channel in range(2)]
            captured[index].append(np.column_stack(channels))
    callback = capture_type(capture)
    CALLBACKS.append(callback)

    def status(source):
        props = properties(source)
        item = C.c_void_p(first(props))
        result = ""
        while item.value:
            if prop_name(item) == b"status":
                result = prop_description(item).decode()
            next_property(C.byref(item))
        destroy_properties(props)
        return result

    fixtures = root.parent / "tests/fixtures"
    signals = []
    for language in ("russian", "english"):
        with wave.open(str(fixtures / f"{language}.wav"), "rb") as audio:
            rate = audio.getframerate()
            raw = np.frombuffer(audio.readframes(audio.getnframes()), dtype="<i2").astype(np.float32) / 32768
        divisor = gcd(rate, 48000)
        signals.append(resample_poly(raw, 48000 // divisor, rate // divisor).astype(np.float32))

    sources, filters = [], []
    try:
        for index in range(2):
            source = create(b"stream_guard_synthetic_input", f"Synthetic source {index}".encode(), None)
            assert source
            sources.append(source)
            settings = data_create()
            set_bool(settings, b"demo", True)
            filtered = create(b"stream_guard_audio_filter_v2", f"Native filter {index}".encode(), settings)
            data_release(settings)
            assert filtered
            filters.append(filtered)
            add_filter(source, filtered)
            add_capture(source, callback, index + 1)
        for filtered in filters:
            for retry in range(60):
                diagnostic = status(filtered)
                if diagnostic.startswith(("ACTIVE", "WARMUP", "MUTED")):
                    break
                time.sleep(0.1)
            assert diagnostic.startswith(("ACTIVE", "WARMUP")), diagnostic

        block_size = 4800
        blocks = int(np.ceil((max(map(len, signals)) + 6 * 48000) / block_size))
        start = time.perf_counter()
        for block in range(blocks):
            time.sleep(max(0, start + block * .1 - time.perf_counter()))
            timestamp = clock()
            for index, source in enumerate(sources):
                data = signals[index][block * block_size:(block + 1) * block_size]
                if len(data) < block_size:
                    data = np.pad(data, (0, block_size - len(data)))
                left = np.ascontiguousarray(data, dtype=np.float32)
                right = left.copy()
                planes = (C.c_void_p * 8)(left.ctypes.data, right.ctypes.data)
                output_audio(source, C.byref(SourceAudio(planes, block_size, 2, 8, 48000, timestamp)))
        report = {"host": "actual OBS 33.0.3 core", "two_sources_realtime": True,
                  "user_scenes_modified": False, "microphone_captured": False, "sources": []}
        for index, language in enumerate(("russian", "english")):
            assert captured[index], "OBS capture callback produced no audio"
            result = np.concatenate(captured[index])
            assert not np.any(result[:5 * 48000]), "Unbuffered startup audio leaked"
            assert np.any(result[5 * 48000:]), "All ordinary speech was muted"
            center = (7.1 if index == 0 else 5.5) + 5
            assert not np.any(result[round((center - .05) * 48000):round((center + .05) * 48000)]), "Target word was not muted"
            np.testing.assert_array_equal(result[:, 0], result[:, 1])
            diagnostic = status(filters[index])
            assert diagnostic.startswith("ACTIVE") and "Late detections: 0" in diagnostic, diagnostic
            assert "Matches: 0" not in diagnostic, diagnostic
            target = root / "test-output" / f"obs-native-{language}-delayed.wav"
            with wave.open(str(target), "wb") as audio:
                audio.setnchannels(2)
                audio.setsampwidth(2)
                audio.setframerate(48000)
                audio.writeframes((np.clip(result, -1, 1) * 32767).astype("<i2").tobytes())
            report["sources"].append({"language": language, "output_frames": len(result), "status": diagnostic,
                                      "startup_silence": "passed", "target_muted": "passed", "stereo_preserved": "passed"})
        # Verify the user-facing panic option through OBS's real update callback.
        panic = data_create()
        set_bool(panic, b"panic", True)
        update_source(filters[0], panic)
        data_release(panic)
        block = np.full(block_size, .5, dtype=np.float32)
        output_audio(sources[0], C.byref(SourceAudio((C.c_void_p * 8)(block.ctypes.data, block.ctypes.data),
                                                   block_size, 2, 8, 48000, clock())))
        assert not np.any(captured[0][-1]), "OBS panic option leaked audio"
        report["panic_option"] = "passed"
        # Exercise the new native settings path through OBS, including the
        # safe failure when the user disables both recognition languages.
        invalid = data_create()
        set_bool(invalid, b"panic", False)
        set_bool(invalid, b"language_ru", False)
        set_bool(invalid, b"language_en", False)
        update_source(filters[0], invalid)
        data_release(invalid)
        assert status(filters[0]).startswith("MUTED"), "No-language configuration did not mute the source"
        output_audio(sources[0], C.byref(SourceAudio((C.c_void_p * 8)(block.ctypes.data, block.ctypes.data),
                                                   block_size, 2, 8, 48000, clock())))
        assert not np.any(captured[0][-1]), "Invalid language configuration passed raw audio"
        restore = data_create()
        set_bool(restore, b"language_ru", True)
        update_source(filters[0], restore)
        data_release(restore)
        for retry in range(60):
            diagnostic = status(filters[0])
            if diagnostic.startswith(("WARMUP", "MUTED")):
                break
            time.sleep(.1)
        assert diagnostic.startswith("WARMUP"), diagnostic
        report["language_selection_and_invalid_configuration"] = "passed"
        version = json.loads((root / "version.json").read_text(encoding="utf-8"))["version"]
        binary = root / f"stage-{version}/stream-guard/stream-guard.dll"
        report.update(version=version, plugin_sha256=hashlib.sha256(binary.read_bytes()).hexdigest(), checks_passed=True)
        (root / "test-output/obs-audio.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(json.dumps(report, indent=2))
    finally:
        for index, source in enumerate(sources):
            remove_capture(source, callback, index + 1)
            if index < len(filters):
                remove_filter(source, filters[index])
                release(filters[index])
            release(source)
