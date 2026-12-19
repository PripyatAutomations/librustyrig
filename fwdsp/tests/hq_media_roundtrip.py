"""Exercise real client/server fwdsp Opus pipelines in both directions.

PCM -> client TX -> server RX -> server TX -> client RX -> PCM.
Repeat with roles reversed. This deliberately exercises the *real* worker
recipes and framed IPC; it does not substitute for a live WS/PTT soak test.
No Python runtime dependency is added to RustyRig itself.
"""
import array
import math
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import time

ROOT = Path.cwd()
ENV = dict(os.environ, LD_LIBRARY_PATH=str(ROOT) +
           (":" + os.environ["LD_LIBRARY_PATH"] if os.environ.get("LD_LIBRARY_PATH") else ""))
PROFILES = {"opus": (16000, 1, 600), "op48": (48000, 1, 600),
            "ops2": (48000, 2, 600)}
SENTINEL = "GStreamer error:"

def unpack(data):
    out = []
    while data:
        assert len(data) >= 4, "truncated IPC header"
        word = int.from_bytes(data[:4], "big")
        length = word & 0x1fffffff
        assert 0 < length <= len(data) - 4, ("truncated IPC body", length)
        out.append(data[4:4 + length])
        data = data[4 + length:]
    return out

def pack(chunks):
    return b"".join(len(x).to_bytes(4, "big") + x for x in chunks)

def relay_wire(codec, chunks, direction):
    """Model a complete RR binframe at each encoded network hop.

    Wire header is the exact 28-byte librrprotocol/ws.binframe.h v2
    layout. Never infer stream codec or PCM channel count from payload.
    """
    routed = []
    sequence = 0
    for payload in chunks:
        sequence += 1
        header = struct.pack("!2sBB4sBBBBIIQ", b"RR", 2, 1,
                             codec.encode("ascii"), direction, 255, 255, 7,
                             sequence, len(payload), 0)
        frame = header + payload
        magic, version, subsystem, magic_codec, wire_dir, vfo, rig, stream, seq, length, timestamp = (
            struct.unpack("!2sBB4sBBBBIIQ", frame[:28]))
        assert (magic, version, subsystem) == (b"RR", 2, 1)
        assert magic_codec == codec.encode("ascii")
        assert (wire_dir, vfo, rig, stream) == (direction, 255, 255, 7)
        assert seq == sequence and length == len(frame) - 28
        assert timestamp == 0
        routed.append(frame[28:])
    return routed

def pcm_generate(rate, channels, blocks=35):
    wave = array.array("h")
    for i in range(rate // 50 * blocks):
        wave.append(round(12000 * math.sin(2 * math.pi * 600 * i / rate)))
        if channels == 2:
            wave.append(round(12000 * math.sin(2 * math.pi * 1900 * i / rate)))
    if sys.byteorder != "little":
        wave.byteswap()
    return wave.tobytes()

def pcm_read(data, channels):
    assert len(data) % (2 * channels) == 0
    out = array.array("h")
    out.frombytes(data)
    if sys.byteorder != "little":
        out.byteswap()
    return [out[lane::channels] for lane in range(channels)]

def tone_energy(samples, hz, rate):
    # Coherent tone magnitude; works with Opus delays and arbitrary packet splits.
    n = len(samples)
    re = sum(v * math.cos(2 * math.pi * hz * i / rate) for i, v in enumerate(samples))
    im = sum(v * math.sin(2 * math.pi * hz * i / rate) for i, v in enumerate(samples))
    return math.hypot(re, im) / max(1, n)

def run_worker(cfg, codec, role, data):
    command = [str(ROOT / "fwdsp-worker"), "-f", str(cfg), "-c", codec]
    if role == "tx":
        command.append("-t")
    else:
        command.append("-H")
    # A stereo decoder can return >128 kB in 0.7s; ordinary pipe
    # buffering would stall the child before the parent reads it.
    with tempfile.TemporaryFile() as stdout, tempfile.TemporaryFile() as stderr:
        proc = subprocess.Popen(command, stdin=subprocess.PIPE,
                                stdout=stdout, stderr=stderr, env=ENV)
        try:
            # Appsrc's leaky queues require realistic 20 ms pacing.
            for chunk in unpack(data):
                proc.stdin.write(len(chunk).to_bytes(4, "big") + chunk)
                proc.stdin.flush()
                time.sleep(.02)
            proc.stdin.close()
            proc.wait(timeout=25)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        stdout.seek(0)
        stderr.seek(0)
        output, errors = stdout.read(), stderr.read()
    log = errors.decode(errors="replace")
    assert proc.returncode == 0 and SENTINEL not in log and "CRITICAL" not in log, (
        codec, role, proc.returncode, log)
    frames = unpack(output)
    assert frames, (codec, role, "no worker output", log)
    return frames

def verify(decoded, rate, channels, stage):
    lanes = pcm_read(decoded, channels)
    assert len(lanes[0]) >= rate // 6, (stage, "insufficient decoded audio")
    assert max(abs(x) for x in lanes[0]) > 200, (stage, "silent L")
    if channels == 2:
        assert max(abs(x) for x in lanes[1]) > 200, (stage, "silent R")
        # Each lane must retain its original tone; L/R folding would make
        # both tests fail despite providing plenty of nonzero output.
        left_600 = tone_energy(lanes[0], 600, rate)
        left_1900 = tone_energy(lanes[0], 1900, rate)
        right_600 = tone_energy(lanes[1], 600, rate)
        right_1900 = tone_energy(lanes[1], 1900, rate)
        assert left_600 > max(1, left_1900) * 4, (stage, "left crosstalk", left_600, left_1900)
        assert right_1900 > max(1, right_600) * 4, (stage, "right crosstalk", right_1900, right_600)

def compiled_recipes(work):
    src = work / "codec_defaults.c"
    src.write_text("""#include <stdio.h>
#include "fwdsp/default-pipelines.h"
struct entry { const char *key, *value, *desc; };
static struct entry pipelines[] = {
 FWDSP_AUDIO_PIPELINE_DEFAULTS(FWDSP_RIG_PCM_SOURCE)
};
int main(void) {
 for (unsigned i=0;i<sizeof(pipelines)/sizeof(pipelines[0]);i++)
    printf("%s\\t%s\\n",pipelines[i].key+9,pipelines[i].value);
}
""")
    exe = work / "codec_defaults"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-I.", str(src), "-o", str(exe)], cwd=ROOT, check=True)
    return dict(line.split("\t", 1) for line in
                subprocess.check_output([str(exe)], text=True).splitlines())

with tempfile.TemporaryDirectory(prefix="rr-hq-media-") as temp:
    work = Path(temp)
    recipes = compiled_recipes(work)
    for codec, (rate, channels, _) in PROFILES.items():
        tx, rx = recipes[codec + ".tx"], recipes[codec + ".rx"]
        assert ("rate=%u,channels=%u" % (rate, channels)) in tx, (codec, "TX caps")
        assert ("rate=%u,channels=%u" % (rate, channels)) in rx, (codec, "RX caps")
        assert "appsink name=hub-sink" in rx, codec
        # The same source and codec recipes execute on both client and
        # server, with independent worker processes/PCM allocations.
        for role in ("client", "server"):
            cfg = work / (role + "-" + codec + ".cfg")
            cfg.write_text("[fwdsp]\nlog.file=-\n[pipelines]\n" +
                           codec + ".tx=" + tx + "\n" +
                           codec + ".rx=" + rx + "\n")
        for first, second in (("client", "server"), ("server", "client")):
            raw = pcm_generate(rate, channels)
            input_size = rate // 50 * channels * 2
            assert len(raw) % input_size == 0
            chunks = [raw[i:i + input_size] for i in range(0, len(raw), input_size)]
            encoded = run_worker(work / (first + "-" + codec + ".cfg"), codec, "tx", pack(chunks))
            intermediate = b"".join(run_worker(
                work / (second + "-" + codec + ".cfg"), codec, "rx",
                pack(relay_wire(codec, encoded, 1))))
            verify(intermediate, rate, channels, codec + " " + first + "->" + second)
            chunks = [intermediate[i:i + input_size] for i in range(0, len(intermediate), input_size)]
            encoded_back = run_worker(work / (second + "-" + codec + ".cfg"), codec, "tx", pack(chunks))
            decoded = b"".join(run_worker(work / (first + "-" + codec + ".cfg"),
                                          codec, "rx", pack(relay_wire(codec, encoded_back, 0))))
            verify(decoded, rate, channels, codec + " " + second + "->" + first)
            print("PASS: %s %s TX -> %s RX -> %s TX -> %s RX (%uHz/%uch)" %
                  (codec, first, second, second, first, rate, channels), flush=True)
