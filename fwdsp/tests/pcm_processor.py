"""Verify fwdsp transform, capture, and playback pipeline framing."""
import os
from pathlib import Path
import subprocess
import tempfile
import struct
import select
import time

root = Path.cwd()
env = dict(os.environ, LD_LIBRARY_PATH=str(root))
frame = bytes((i % 251 for i in range(640)))
raw_caps = "audio/x-raw,format=S16LE,rate=16000,channels=1,layout=interleaved"
transform_pipeline = (
    "appsrc name=processor-src is-live=true format=time do-timestamp=true "
    f"caps={raw_caps} ! identity ! appsink name=processor-sink "
    "emit-signals=false sync=false max-buffers=8 drop=false"
)
effect_pipeline = (
    "appsrc name=processor-src is-live=true format=time do-timestamp=true "
    f"caps={raw_caps} ! volume volume=0.5 ! appsink name=processor-sink "
    "emit-signals=false sync=false max-buffers=8 drop=false"
)
capture_pipeline = (
    f"audiotestsrc num-buffers=1 samplesperbuffer=320 do-timestamp=true ! {raw_caps} "
    "! appsink name=processor-sink emit-signals=false sync=false "
    "max-buffers=8 drop=false"
)
playback_pipeline = (
    f"appsrc name=processor-src is-live=true format=time do-timestamp=true caps={raw_caps} "
    "! fakesink sync=false"
)


def run_fwdsp(work, config, pipeline, input_bytes=b"", mode="auto", device_rate=None):
    config_path = work / "processor.cfg"
    config_path.write_text(config)
    argv = [str(root / "fwdsp-worker"), "-f", str(config_path), "-T", "-M", mode,
            *([] if device_rate is None else ["-R", str(device_rate)]), "-p", pipeline]
    if mode == "native":
        # A live appsrc stays connected while GStreamer asynchronously enters
        # PLAYING. Closing stdin immediately races READY against EOS and can
        # produce a false negative despite a working processor.
        with subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, env=env, cwd=work) as process:
            process.stdin.write(input_bytes)
            process.stdin.flush()
            diagnostic = bytearray()
            deadline = time.monotonic() + 5
            while b"RRREADY1 PLAYING" not in diagnostic and time.monotonic() < deadline:
                readable, _, _ = select.select([process.stderr], [], [], 0.1)
                if readable:
                    chunk = os.read(process.stderr.fileno(), 4096)
                    if not chunk:
                        break
                    diagnostic.extend(chunk)
                if process.poll() is not None:
                    break
            # EOF *after* READY allows the worker to finish processing and
            # finalize its output without changing the native PCM contract.
            process.stdin.close()
            process.stdin = None
            output, remainder = process.communicate(timeout=10)
            result = subprocess.CompletedProcess(argv, process.returncode,
                                                 output, bytes(diagnostic) + remainder)
            assert result.returncode == 0, result.stderr.decode(errors="replace")
    else:
        result = subprocess.run(argv, input=input_bytes, capture_output=True,
                                env=env, cwd=work, timeout=10, check=True)
    assert b"GStreamer error:" not in result.stderr, result.stderr.decode(errors="replace")
    if mode == "native":
        assert result.stderr.count(b"RRREADY1 PLAYING") == 1, (
            "native worker never acknowledged GStreamer PLAYING exactly once",
            result.stderr.decode(errors="replace"),
        )
    return result


def assert_pcm_frame(stdout, expected):
    assert len(stdout) >= 4, "fwdsp produced no PCM frame"
    output_len = int.from_bytes(stdout[:4], "big")
    assert output_len == len(expected), (output_len, len(expected))
    assert stdout[4:4 + output_len] == expected


with tempfile.TemporaryDirectory() as temp:
    work = Path(temp)
    config = "[fwdsp]\nlog.file=-\n"
    framed_input = len(frame).to_bytes(4, "big") + frame

    # Two-ended processor with a pipeline selected inline.
    result = run_fwdsp(work, config, transform_pipeline, framed_input,
        mode="bidirectional")
    assert_pcm_frame(result.stdout, frame)

    # Native LV2/effect workers retain 44.1/48 kHz mono/stereo clock domains.
    # The legacy bidirectional process remains restricted to codec PCM.
    for rate, channels in ((44100, 1), (48000, 1), (48000, 2)):
        native_caps = f"audio/x-raw,format=S16LE,rate={rate},channels={channels},layout=interleaved"
        native_effect = (
            "appsrc name=processor-src is-live=true format=time do-timestamp=true "
            f"caps={native_caps} ! identity ! "
            "appsink name=processor-sink sync=false max-buffers=8 drop=false"
        )
        pcm = struct.pack('<h', 1100) * (rate // 50 * channels)
        result = run_fwdsp(work, config, native_effect,
                           struct.pack('!I', len(pcm)) + pcm, mode="native")
        assert_pcm_frame(result.stdout, pcm)

    legacy_mono_hq = subprocess.run(
        [str(root / "fwdsp-worker"), "-f", str(work / "processor.cfg"),
         "-T", "-M", "process", "-p", native_effect.replace("channels=2", "channels=1")],
        input=struct.pack('!I', len(pcm)) + pcm, capture_output=True,
        env=env, cwd=work, timeout=10,
    )
    assert legacy_mono_hq.returncode != 0, "legacy codec processor accepted a native-rate mono effect"

    # Device PCM rates are normalized by the isolated DSP process, preserving duration.
    native_pipeline = (
        "appsrc name=processor-src is-live=true format=time do-timestamp=true "
        "caps=audio/x-raw,format=S16LE,rate=12000,channels=1,layout=interleaved "
        "! audioresample ! audio/x-raw,format=S16LE,rate=16000,channels=1,layout=interleaved "
        "! appsink name=processor-sink sync=false max-buffers=8 drop=false"
    )
    native_pcm = struct.pack('<h', 1000) * 1200
    result = run_fwdsp(work, config, native_pipeline, struct.pack('!I', len(native_pcm)) + native_pcm, mode='resample')
    decoded = b''
    position = 0
    while position < len(result.stdout):
        size = int.from_bytes(result.stdout[position:position+4], 'big')
        assert size and position + 4 + size <= len(result.stdout)
        decoded += result.stdout[position+4:position+4+size]
        position += 4 + size
    assert 3000 <= len(decoded) <= 3400, ('12-to-16kHz duration mismatch', len(decoded))
    assert max(struct.unpack('<' + 'h' * (len(decoded)//2), decoded)) >= 900

    # A real GStreamer effect modifies PCM while preserving its framing.
    loud_frame = struct.pack("<h", 12000) * 320
    loud_input = len(loud_frame).to_bytes(4, "big") + loud_frame
    result = run_fwdsp(work, config, effect_pipeline, loud_input,
        mode="bidirectional")
    assert len(result.stdout) >= 4 + len(loud_frame), len(result.stdout)
    effect_len = int.from_bytes(result.stdout[:4], "big")
    assert effect_len == len(loud_frame), effect_len
    effected = struct.unpack("<320h", result.stdout[4:4 + effect_len])
    assert all(abs(sample - 6000) <= 2 for sample in effected), effected[:8]

    # Config-selected proc pipeline also uses the normal -T framing.
    named_config = config + "[pipelines]\nproc.identity=" + transform_pipeline + "\n"
    config_path = work / "processor.cfg"
    config_path.write_text(named_config)
    result = subprocess.run(
        [str(root / "fwdsp-worker"), "-f", str(config_path), "-T", "-M", "process",
         "-P", "proc.identity"],
        input=framed_input,
        capture_output=True,
        env=env,
        cwd=work,
        timeout=10,
        check=True,
    )
    assert_pcm_frame(result.stdout, frame)

    # Named source endpoint resolves through the src.* namespace.
    named_src_config = config + "[pipelines]\nsrc.rig0=" + capture_pipeline + "\n"
    config_path.write_text(named_src_config)
    result = subprocess.run(
        [str(root / "fwdsp-worker"), "-f", str(config_path), "-T", "-M", "capture",
         "-P", "src.rig0"],
        capture_output=True,
        env=env,
        cwd=work,
        timeout=10,
        check=True,
    )
    assert len(result.stdout) >= 4, "named source endpoint produced no PCM frame"
    assert int.from_bytes(result.stdout[:4], "big") == 640

    # Source-only pipeline frames captured PCM to stdout.
    result = run_fwdsp(work, config, capture_pipeline, mode="capture")
    assert len(result.stdout) >= 4, "capture pipeline produced no PCM frame"
    captured_len = int.from_bytes(result.stdout[:4], "big")
    assert captured_len == 640, captured_len
    assert len(result.stdout) >= 4 + captured_len, len(result.stdout)
    assert captured_len % 2 == 0

    # Sink-only pipeline accepts framed PCM and does not produce stdout data.
    result = run_fwdsp(work, config, playback_pipeline, framed_input,
        mode="playback")
    assert result.stdout == b"", result.stdout

    stereo_file = work / "stereo.pcm"
    stereo_pipeline = playback_pipeline.replace("channels=1", "channels=2").replace("fakesink sync=false", f"filesink location={stereo_file} sync=false")
    stereo_pcm = struct.pack('<hh', 1000, -2000) * 320
    result = run_fwdsp(work, config, stereo_pipeline, struct.pack('!I', len(stereo_pcm)) + stereo_pcm, mode='playback')
    assert result.stdout == b"", result.stdout
    assert stereo_file.read_bytes() == stereo_pcm, "stereo output changed left/right samples"

    # Runtime -R selection overrides the pipeline's stored appsrc and
    # device rate caps without editing the pipeline launch string.
    hq_path = work / "hq-stereo.pcm"
    hq_pipeline = (
        "appsrc name=processor-src is-live=true format=time do-timestamp=true "
        "caps=audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved ! "
        "audioconvert ! audioresample ! "
        "capsfilter name=processor-device-caps caps=audio/x-raw,rate=48000 ! "
        f"filesink location={hq_path} sync=false"
    )
    for rate in (44100, 48000):
        result = run_fwdsp(work, config, hq_pipeline,
            struct.pack('!I', len(stereo_pcm)) + stereo_pcm,
            mode="playback", device_rate=rate)
        assert result.stdout == b""
        assert hq_path.read_bytes() == stereo_pcm, (
            f"HQ device PCM payload was changed by -R {rate}")
        hq_path.unlink()

    # A native-rate capture contract MUST emit native-rate PCM. Legacy
    # 16k capture remains available when -R is not selected; the caller's
    # visible graph resampler is then responsible for any rate conversion.
    for rate in (44100, 48000):
        native_capture = (
            "audiotestsrc num-buffers=1 samplesperbuffer=960 do-timestamp=true ! "
            "audioconvert ! "
            "capsfilter name=processor-device-caps caps=audio/x-raw,rate=48000 ! "
            "audioresample ! "
            f"audio/x-raw,format=S16LE,rate={rate},channels=1,layout=interleaved ! "
            "appsink name=processor-sink emit-signals=false sync=false "
            "max-buffers=8 drop=false"
        )
        result = run_fwdsp(work, config, native_capture, mode="capture", device_rate=rate)
        assert len(result.stdout) >= 4, f"native {rate} Hz capture had no PCM"
        pcm_bytes = int.from_bytes(result.stdout[:4], "big")
        assert pcm_bytes > 0 and pcm_bytes % 2 == 0, (rate, pcm_bytes)

    # A configuration that advertises a native-rate endpoint but still
    # emits legacy 16k PCM must be refused rather than clocked at 48k.
    legacy_capture = (
        # Run for two seconds at 48 kHz so the worker can negotiate and
        # reject wrong-rate samples before reaching EOS on slower hosts.
        "audiotestsrc is-live=true num-buffers=100 samplesperbuffer=960 do-timestamp=true ! "
        "audioconvert ! "
        "capsfilter name=processor-device-caps caps=audio/x-raw,rate=48000 ! "
        "audioresample ! "
        "audio/x-raw,format=S16LE,rate=16000,channels=1,layout=interleaved ! "
        "appsink name=processor-sink emit-signals=false sync=false "
        "max-buffers=8 drop=false"
    )
    result = run_fwdsp(work, config, legacy_capture, mode="capture")
    assert len(result.stdout) >= 4, "legacy capture failed its 16k PCM contract"
    # Capture runs on its own live GStreamer clock. Keep stdin open while
    # the test source negotiates: subprocess.run(input=b"") injects EOF at
    # launch and can end the worker before its first wrong-rate buffer.
    mismatched_argv = [
        str(root / "fwdsp-worker"), "-f", str(work / "processor.cfg"),
        "-T", "-M", "capture", "-R", "48000", "-p", legacy_capture
    ]
    with subprocess.Popen(mismatched_argv, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          env=env, cwd=work) as worker:
        time.sleep(1.5)
        if worker.poll() is None:
            worker.stdin.close()
            worker.stdin = None
        output, diagnostic = worker.communicate(timeout=10)
    assert b"produced unsupported S16LE output" in diagnostic, (
        "wrong-rate native capture was accepted", diagnostic.decode(errors="replace"))
    assert not output, "wrong-rate capture leaked PCM frames"

    # Device rate arguments are never accepted for ordinary codec/transform
    # workers, or silently ignored when the required capsfilter is missing.
    config_path.write_text(config)
    bad = subprocess.run(
        [str(root / "fwdsp-worker"), "-f", str(config_path), "-T", "-M", "process",
         "-R", "48000", "-p", transform_pipeline],
        capture_output=True, env=env, cwd=work, timeout=10)
    assert bad.returncode == 2, bad.stderr.decode(errors="replace")
    bad = subprocess.run(
        [str(root / "fwdsp-worker"), "-f", str(config_path), "-T", "-M", "playback",
         "-R", "44100", "-p", stereo_pipeline],
        input=struct.pack('!I', len(stereo_pcm)) + stereo_pcm,
        capture_output=True, env=env, cwd=work, timeout=10)
    assert bad.returncode != 0, "missing device capsfilter silently accepted"

    # Named sink endpoint resolves through the sink.* namespace.
    named_sink_config = config + "[pipelines]\nsink.rig0=" + playback_pipeline + "\n"
    config_path.write_text(named_sink_config)
    result = subprocess.run(
        [str(root / "fwdsp-worker"), "-f", str(config_path), "-T", "-M", "playback",
         "-P", "sink.rig0"],
        input=framed_input,
        capture_output=True,
        env=env,
        cwd=work,
        timeout=10,
        check=True,
    )
    assert result.stdout == b"", result.stdout

    # The temporary rig TX endpoint finalizes an Ogg/Vorbis file on input EOF.
    ogg_path = work / "rig-tx.ogg"
    ogg_pipeline = (
        f"appsrc name=processor-src is-live=true format=time do-timestamp=true caps={raw_caps} "
        "! audioconvert ! audioresample ! vorbisenc quality=0.3 ! oggmux ! filesink location="
        + str(ogg_path)
    )
    result = run_fwdsp(work, config, ogg_pipeline, framed_input, mode="playback")
    assert result.stdout == b"", result.stdout
    assert ogg_path.exists() and ogg_path.stat().st_size > 4, "Ogg file was not finalized"
    assert ogg_path.read_bytes()[:4] == b"OggS", "rig TX endpoint did not write an Ogg stream"

    print("PASS: fwdsp native-rate mono/stereo effects, -T processor modes, -R device clocks, PCM routing, Ogg/Vorbis")
