#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# h700ctl.py — host side of the virtual RG34XX-SP (QEMU `-M rg34xxsp`). Python standard library only.
#   h700ctl.py key QMP NAME [MS]            press and release a control (table: emulator/README.md), MS held
#   h700ctl.py set QMP OBJECT PROPERTY JSON  set a model property, e.g. `set QMP pmic battery-percent 42`
#   h700ctl.py shot QMP OUT.png              save the panel picture (QMP screendump) as a PNG
#   h700ctl.py tone WAV START END [HZ]       dominant frequency and peak of the captured sound between two
#                                            byte offsets of a `-audiodev wav` file
#   h700ctl.py expect keys|sticks|lid        the event list h700-guest-check must record for that step
#   h700ctl.py same A.png B.png              two panel pictures this tool saved: how many pixels are equal, and
#                                            how many are within 2 per channel (a report, not a verdict)
#   h700ctl.py watch LOG QMP WAV PREFIX [TF2]  follow the guest console log of h700-test.sh and act on the
#                                            `== step: ...` lines that h700-guest-check prints (see there);
#                                            what it did goes to PREFIX.host.txt, pictures to
#                                            PREFIX.screen-NAME.png; TF2 is the card image the tf2-insert
#                                            step puts into the second slot
#   h700ctl.py selftest QEMU                 start the machine paused with no image and check that every
#                                            modelled block, control and host property is there (the CI
#                                            check that needs no ReduxOS image); a second short start with
#                                            `gpu=on` checks the GPU model, which the default machine lacks
# The controls go in as key events (QMP input-send-event) to the machine's input model, which moves the pads
# of the modelled pin controller; nothing is written into the guest.
import json, math, os, socket, struct, sys, time, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "image", "qemu"))
import screen  # noqa: E402  (image/qemu/screen.py: PPM -> PNG, statistics)

# control -> (QEMU key, input device the kernel reports it on, Linux key code). Device tree: gpio-keys-gamepad
# and gpio-keys-volume in kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts; "pad" is udevmon's merged
# "ReduxOS Gamepad" (image/rootfs/etc/interception/). Order = the order the test presses them.
CONTROLS = [
    ("A", "x", "pad", 0x131), ("B", "z", "pad", 0x130), ("Y", "a", "pad", 0x134), ("X", "s", "pad", 0x133),
    ("START", "ret", "pad", 0x13b), ("SELECT", "shift_r", "pad", 0x13a), ("UP", "up", "pad", 0x220),
    ("R2", "2", "pad", 0x139), ("LEFT", "left", "pad", 0x222), ("RIGHT", "right", "pad", 0x223),
    ("L1", "q", "pad", 0x136), ("L2", "1", "pad", 0x138), ("R1", "w", "pad", 0x137), ("DOWN", "down", "pad", 0x221),
    ("VOLUP", "equal", "vol", 0x73), ("VOLDOWN", "minus", "vol", 0x72), ("MENU", "esc", "pad", 0x13c),
    ("L3", "3", "pad", 0x13d), ("R3", "4", "pad", 0x13e),
]
QKEY = {c[0]: c[1] for c in CONTROLS}
QKEY["POWER"] = "p"
# stick steps: (property, ADC value). The board DT inverts both X axes (abs-range <4096 0>).
STICKS = [("left-x", 4095), ("left-x", 2048), ("left-y", 4095), ("left-y", 2048),
          ("right-x", 0), ("right-x", 2048), ("right-y", 0), ("right-y", 2048)]
# adc-joystick: ABS_X, ABS_Y, ABS_RX, ABS_RY
AXIS_CODE = {"left-x": 0, "left-y": 1, "right-x": 3, "right-y": 4}


def axis_value(prop, adc):
    """What adc-joystick reports for an ADC value: both X axes have abs-range <4096 0> in the board DT."""
    return 4096 - adc if prop.endswith("-x") else adc


class Qmp:
    def __init__(self, path, timeout=30):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.settimeout(timeout)
        self.s.connect(path)
        self.f = self.s.makefile("rwb")
        self.f.readline()
        self.cmd("qmp_capabilities")

    def cmd(self, name, args=None):
        d = {"execute": name}
        if args is not None:
            d["arguments"] = args
        self.f.write(json.dumps(d).encode() + b"\n")
        self.f.flush()
        while True:
            line = self.f.readline()
            if not line:
                raise RuntimeError("QMP closed")
            m = json.loads(line)
            if "error" in m:
                raise RuntimeError("%s: %s" % (name, m["error"].get("desc")))
            if "return" in m:
                return m["return"]

    def key(self, qcode, down):
        self.cmd("input-send-event", {"events": [
            {"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": qcode}}}]})

    def tap(self, control, ms=150):
        q = QKEY.get(control.upper(), control)
        self.key(q, True)
        time.sleep(ms / 1000)
        self.key(q, False)

    def set(self, obj, prop, value):
        self.cmd("qom-set", {"path": "/machine/" + obj, "property": prop, "value": value})

    def get(self, obj, prop):
        return self.cmd("qom-get", {"path": "/machine/" + obj, "property": prop})

    def codec(self):
        """The codec model's counters: 'codec: starts=1 frames=...' (streams started, frames taken from the DMA)."""
        return "codec: " + " ".join("%s=%d" % (n, self.get("codec", n)) for n in ("starts", "frames"))

    def codec_late(self):
        """Microseconds the codec model's latest pull ran after it was due since the last call (reads, then clears)."""
        late = self.get("codec", "late-max-us")
        self.set("codec", "late-max-us", 0)
        return late

    def shot(self, png):
        """Save the panel picture; returns (one-line report, (width, height, RGB bytes))."""
        ppm = png + ".ppm"
        self.cmd("screendump", {"filename": ppm, "format": "ppm"})
        w, h, px = screen.read_ppm(ppm)
        screen.write_png(png, w, h, px)
        os.remove(ppm)
        return screen.stats(w, h, px), (w, h, px)


def changed(a, b):
    """Per mille of pixels that differ between two pictures of the same size, or -1."""
    if a[:2] != b[:2]:
        return -1
    w, h, pa = a
    pb = b[2]
    n = sum(1 for i in range(0, w * h * 3, 3) if pa[i:i + 3] != pb[i:i + 3])
    return (n * 1000 + w * h - 1) // (w * h)


def read_png(path):
    """(width, height, RGB bytes) of a PNG that screen.write_png() wrote: 8-bit RGB, one IDAT, filter 0 on every
    row. Anything else is refused; this is not a general PNG reader."""
    with open(path, "rb") as f:
        d = f.read()
    if d[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file: " + path)
    pos, idat, head = 8, b"", None
    while pos + 8 <= len(d):
        n, t = struct.unpack_from(">I4s", d, pos)
        body = d[pos + 8:pos + 8 + n]
        if t == b"IHDR":
            head = struct.unpack(">IIBBBBB", body)
        elif t == b"IDAT":
            idat += body
        pos += 12 + n
    if head is None or head[2:] != (8, 2, 0, 0, 0):
        raise ValueError("not an 8-bit RGB PNG without interlace: " + path)
    w, h = head[:2]
    raw = zlib.decompress(idat)
    row = 1 + w * 3
    if len(raw) != h * row or any(raw[y * row] for y in range(h)):
        raise ValueError("a PNG this tool did not write (row filter): " + path)
    return w, h, b"".join(raw[y * row + 1:(y + 1) * row] for y in range(h))


def same(a, b):
    """'pixels=N equal=N within2=N': how many pixels of two pictures are equal and how many differ by at most 2
    in every channel, or 'sizes-differ'."""
    if a[:2] != b[:2]:
        return "sizes-differ %dx%d %dx%d" % (a[0], a[1], b[0], b[1])
    w, h, pa = a
    pb = b[2]
    eq = near = 0
    for i in range(0, w * h * 3, 3):
        if pa[i:i + 3] == pb[i:i + 3]:
            eq += 1
        elif all(abs(pa[i + k] - pb[i + k]) <= 2 for k in (0, 1, 2)):
            near += 1
    return "pixels=%d equal=%d within2=%d" % (w * h, eq, eq + near)


def wav_rate(path):
    """Sample rate and channel count from the header QEMU's wav backend writes when it opens the file."""
    with open(path, "rb") as f:
        h = f.read(44)
    if len(h) < 44 or h[:4] != b"RIFF" or h[8:12] != b"WAVE":
        raise ValueError("not a WAV file")
    channels, rate = struct.unpack_from("<HI", h, 22)
    bits = struct.unpack_from("<H", h, 34)[0]
    if bits != 16 or channels not in (1, 2):
        raise ValueError("unexpected WAV format: %d bit, %d channels" % (bits, channels))
    return rate, channels


def tone(path, start, end, want=1000):
    """Loudest half second per channel between two byte offsets: 'tone: L=<Hz>/<peak> R=<Hz>/<peak> ...'"""
    rate, channels = wav_rate(path)
    fb = 2 * channels
    start = max(44, start)
    start -= (start - 44) % fb
    with open(path, "rb") as f:
        f.seek(start)
        d = f.read(max(0, end - start))
    d = d[:len(d) // fb * fb]
    s = struct.unpack("<%dh" % (len(d) // 2), d)
    out = []
    win = rate // 2

    def power(freq, w, step=1):
        """Amplitude of `freq` in w, which holds every `step`-th sample (single-bin DFT)."""
        k = 2 * math.pi * freq * step / rate
        c = sum(x * math.cos(k * i) for i, x in enumerate(w))
        q = sum(x * math.sin(k * i) for i, x in enumerate(w))
        return math.hypot(c, q) * 2 / len(w)

    for n in range(channels):
        ch = s[n::channels]
        if len(ch) < win:
            out.append("%s=0/0" % "LR"[n])
            continue
        best = max(range(0, len(ch) - win + 1, win // 5), key=lambda i: sum(abs(x) for x in ch[i:i + win:8]))
        w = ch[best:best + win]
        # coarse scan on every 4th sample (still above twice the highest frequency scanned), then a fine one
        step = 4 if rate >= 16 * want else 1
        coarse = max(range(want // 2, want * 2, 10), key=lambda fq: power(fq, w[::step], step))
        fine = max((coarse + d / 2 for d in range(-20, 21)), key=lambda fq: power(fq, w))
        out.append("%s=%.1f/%d" % ("LR"[n], fine, max(abs(x) for x in w)))
    return "tone: %s rate=%d frames=%d" % (" ".join(out), rate, len(s) // channels)


# What `props NAME` writes to the host notes: NAME -> (object under /machine, its properties). The values are the
# models' own read-outs and counters (emulator/README.md, "Other things a test can read or change").
RAILS = ["dcdc1", "dcdc2", "dcdc3", "dcdc4", "aldo1", "aldo2", "aldo3", "aldo4", "bldo1", "bldo2", "bldo3", "bldo4",
         "cldo1", "cldo2", "cldo3", "cldo4", "cpusldo", "boost"]
MALI_JOBS = ["null", "write-value", "cache-flush", "compute", "vertex", "geometry", "tiler", "fused", "fragment",
             "indexed-vertex"]
VE_H264 = ["h264-finished", "h264-unsupported", "h264-slices-cavlc", "h264-slices-cabac", "h264-max-decode-us",
           "h264-mb-intra", "h264-mb-p", "h264-mb-b", "h264-mb-skip", "h264-mb-pcm", "h264-tools",
           "h264-last-error", "h264-last-unsupported"]
# the GPU model's renderer (rg34xxsp-gpu-decode.c, -bifrost.c, -raster.c): draw calls executed, kept without a
# frame, dropped whole by reason; what the shaders and the rasteriser did; frames rendered and their host time
MALI_RENDER = (["draws-executed", "draws-kept-lost"]
               + ["draws-dropped-" + r for r in ("opcode", "shader", "mode", "format", "state", "limit")]
               + ["unknown-opcodes", "unknown-opcode-list", "last-drop", "vertices-shaded", "triangles-in",
                  "triangles-drawn", "triangles-culled", "instructions-executed", "texels-fetched",
                  "pixels-shaded", "pixels-written", "frames-rendered", "frames-render-fallback", "frame-ms-last",
                  "frame-ms-max", "approx-lod", "tie-break-other"]
               # the 3D part (rg34xxsp-gpu-zs.c, -clip.c, -raster.c): depth and stencil tests, Z/S targets, clipping,
               # mipmap levels, pre-frame shaders recognised, quad lane operations approximated
               + ["depth-tests-passed", "depth-tests-failed", "stencil-tests-passed", "stencil-tests-failed",
                  "zs-early-killed", "zs-frames-written", "zs-frames-preloaded", "zs-unsupported",
                  "zs-cleared-without-draws", "primitives-clipped", "primitives-clipped-away", "clip-vertices"]
               + ["mip-samples-level%d" % i for i in range(3)]
               + ["mip-samples-level3-up", "mip-level-max", "frame-shaders-recognised", "frame-shaders-unknown",
                  "lane-ops-approx", "frame-ms-max-what"])
PROPS = {
    "bt": ("bt", ["link-state", "enable", "baud", "uart-baud", "firmware-loaded", "firmware-fragments",
                  "firmware-bytes", "firmware-sequence-errors", "firmware-version", "commands", "unknown-commands",
                  "last-unknown-opcode", "lost-rx-bytes", "lost-tx-bytes", "bad-frames", "power-ups", "address"]),
    "wlan": ("wlan", ["powered", "firmware-bytes", "cmd5-count", "h2c-count", "tx-count", "rx-count",
                      "probe-responses"]),
    "crypto": ("crypto", ["tasks", "errors", "cipher-tasks", "hash-tasks", "trng-tasks", "unavailable"]),
    "leds": ("pio", ["led-power", "led-status"]),
    "vibration": ("pwm", ["vibration", "vibration-starts"]),
    "rails": ("pmic", [r + "-uv" for r in RAILS] + [r + "-on" for r in RAILS]),
    "guard": ("opp-guard", ["state", "opp-count", "speed-bin", "rail"]),
    # the video engine (rg34xxsp-ve.c): decode jobs by codec, the last picture, IOMMU faults of its DMA, and the
    # H.264 decoder's own counters (rg34xxsp-ve-h264.c: slices by entropy coder, macroblocks by kind, the tools
    # the streams used, the slowest decode, the last error and the last refusal)
    "ve": ("video-engine", ["mpeg2-started", "mpeg2-finished", "mpeg2-errors", "mpeg2-bitstream-bytes",
                            "mpeg2-macroblocks", "last-width", "last-height", "last-picture-type",
                            "last-bitstream-bytes", "last-error", "h264-started", "h264-errors",
                            "h264-bitstream-bytes", "hevc-started", "hevc-errors", "vp8-started", "vp8-errors",
                            "other-triggers", "dma-faults"] + VE_H264),
    # the GPU (rg34xxsp-gpu.c; the object exists only with -M rg34xxsp,gpu=on): job slots, job types, frames
    "mali": ("mali", ["resets"] + ["js%d-%s" % (n, w) for n in (0, 1, 2)
                                   for w in ("started", "done", "faulted", "stopped")]
             + ["jobs-" + t for t in MALI_JOBS + ["not-executed", "hung"]]
             + ["mmu-faults", "frames", "frames-cleared", "frames-geometry-dropped", "frames-preload-dropped",
                "rt-unsupported", "clear-pixels", "hang-jobs"] + MALI_RENDER),
}
# steps the guest waits for an answer to (h700-guest-check ask())
ASKED = ("props", "usb-cable", "usb-gadget", "tf2-insert", "tf2-eject", "battery-percent",
         "gpu-machine", "gpu-menu", "gpu-shot", "gpu-hang", "content-shot")


def show(v):
    """A property value as one word of a notes line."""
    if isinstance(v, bool):
        return "true" if v else "false"
    return str(v).replace(" ", "_") or "-"


def watch(log, qmp_path, wav, prefix, tf2=None):
    """Do what each new '== step: ...' line of the console log asks; stop at power-down or when QEMU is gone."""
    q = None
    pos = 0
    tone_start = None
    shots = {}
    notes = open(prefix + ".host.txt", "w")

    def note(text):
        notes.write(text + "\n")
        notes.flush()

    def new_lines():
        """Complete console lines that arrived since the last call."""
        nonlocal pos
        try:
            with open(log, "rb") as f:
                f.seek(pos)
                chunk = f.read()
        except OSError:
            return []
        nl = chunk.rfind(b"\n")
        pos += nl + 1
        return chunk[:nl + 1].decode(errors="replace").splitlines() if nl >= 0 else []

    held = []   # console lines read while waiting for an event; the main loop takes them next

    def seen(event, timeout=6.0):
        """Wait until the guest's recorder has printed '== ev: EVENT' (it does for every event it reads).
        The emulated system can stall for longer than a short press lasts, and gpio-keys reads the pad only
        after its debounce time, so a press of fixed length can be over before the driver looks. Holding
        each control until the guest reports it makes the steps independent of emulation speed."""
        end = time.time() + timeout
        want = "== ev: " + event
        while time.time() < end:
            got = new_lines()
            held.extend(x for x in got if "== ev: " not in x)
            if any(x.rstrip().endswith(want) for x in got):
                return True
            time.sleep(0.05)
        note("no '%s' from the guest within %g s" % (event, timeout))
        return False

    def until(texts, timeout):
        """Wait for a console line that contains one of the texts; returns that text, or None after the timeout.
        Other lines are kept for the main loop."""
        end = time.time() + timeout
        while time.time() < end:
            got = new_lines()
            hit = None
            for x in got:
                t = next((t for t in texts if t in x), None) if hit is None else None
                if t is not None:
                    hit = t
                elif "== ev: " not in x:
                    held.append(x)
            if hit is not None:
                return hit
            time.sleep(0.05)
        return None

    answers = 0
    entered = False     # the kernel's "suspend entry" line can reach the console ahead of the guest's step line

    def answer():
        """Tell the guest that a step is done (its ask() polls the thermal sensor for a change of a degree or
        more): the temperature goes to 50 and 54 degrees in turn, both far from any trip point of the board DT."""
        nonlocal answers
        answers += 1
        q.set("thermal", "temperature", 50000 if answers % 2 else 54000)

    while True:
        if q is None:
            try:
                q = Qmp(qmp_path)
            except OSError:
                time.sleep(0.5)
                if not os.path.exists(log):
                    continue
        lines = held + new_lines()
        del held[:]
        for line in lines:
            if "reboot: Power down" in line:
                note("power-down seen")
                return
            if "PM: suspend entry" in line:
                entered = True
            i = line.find("== step: ")
            if i < 0 or q is None:
                continue
            w = line[i + 9:].split()
            try:
                if w[0] == "shot":
                    line1, shots[w[1]] = q.shot("%s.screen-%s.png" % (prefix, w[1]))
                    note("shot %s: %s" % (w[1], line1))
                elif w[0] == "await":
                    # wait until the frontend has drawn (>= 3 colours, >= half the panel lit), at most w[2]
                    # seconds; then tell the guest through the thermal sensor, which it polls for the change
                    end = time.time() + float(w[2])
                    while True:
                        line1, shots[w[1]] = q.shot("%s.screen-%s.png" % (prefix, w[1]))
                        f = dict(x.split("=") for x in line1.split())
                        if (int(f["colours"]) >= 3 and int(f["lit"].rstrip("%")) >= 50) or time.time() > end:
                            break
                        time.sleep(3)
                    time.sleep(3)   # let a half-drawn first frame finish, then take the picture that counts
                    line1, shots[w[1]] = q.shot("%s.screen-%s.png" % (prefix, w[1]))
                    note("shot %s: %s" % (w[1], line1))
                    q.set("thermal", "temperature", 46000)
                elif w[0] == "diff":
                    note("diff %s %s: %d" % (w[1], w[2], changed(shots[w[1]], shots[w[2]])))
                elif w[0] == "keys":
                    # the guest's recorder prints the step line once its devices are open
                    for _name, key, dev, code in CONTROLS:
                        q.key(key, True)
                        seen("%s:%x=1" % (dev, code))
                        q.key(key, False)
                        seen("%s:%x=0" % (dev, code))
                elif w[0] == "sticks":
                    for prop, value in STICKS:
                        q.set("controls", prop, value)
                        seen("pad:%x=%d" % (AXIS_CODE[prop], axis_value(prop, value)))
                elif w[0] == "lid":
                    q.set("controls", "lid-closed", True)
                    seen("lid:0=1")
                    q.set("controls", "lid-closed", False)
                    seen("lid:0=0")
                elif w[0] == "key":
                    q.tap(w[1], int(w[2]) if len(w) > 2 else 400)
                elif w[0] == "supply":
                    q.set("pmic", "battery-percent", 42)
                    q.set("pmic", "battery-mv", 3650)
                    q.set("pmic", "vbus", True)
                    q.set("thermal", "temperature", 71000)
                elif w[0] == "tone-start":
                    # QEMU makes the file when the codec first plays; none yet means nothing has played
                    tone_start = os.path.getsize(wav) if os.path.exists(wav) else 0
                    note(q.codec())
                elif w[0] == "pcm-mark":
                    # the emulator was held up this long at most since the mark before: h700-test.sh leaves out
                    # a rate window with a hold-up the guest's own frame count cannot survive
                    note("pcm-late: %d" % q.codec_late())
                elif w[0] == "tone-end" and tone_start is not None:
                    time.sleep(1)
                    note(tone(wav, tone_start, os.path.getsize(wav)))
                    note(q.codec())
                elif w[0] == "power-key":
                    q.tap("POWER", 600)
                elif w[0] == "props":
                    # "props leds-low" reads the group "leds" and notes it under the full name
                    obj, names = PROPS[w[1].split("-")[0]]
                    # (the alarm's "state" is itself a list of name=value words, taken at one instant)
                    note("%s: %s" % (w[1], " ".join(str(q.get(obj, n)) if n == "state" else
                                                    "%s=%s" % (n, show(q.get(obj, n))) for n in names)))
                elif w[0] == "usb-cable":
                    # the cable is the AXP717's USB power input: the USB model takes its VBUS from there
                    q.set("pmic", "vbus", w[1] == "in")
                elif w[0] == "usb-gadget":
                    # the model's host enumerates the gadget 120 ms of guest time after the pull-up; wait for it
                    end = time.time() + 30
                    while not str(q.get("usb-otg", "gadget")).startswith("configured") and time.time() < end:
                        time.sleep(0.2)
                    note("usb-gadget: %s bus-resets=%d" % (q.get("usb-otg", "gadget"), q.get("usb-otg", "bus-resets")))
                elif w[0] in ("tf2-insert", "tf2-eject"):
                    # the second slot's card is QEMU drive "sd10"; /machine/tf2 moves the card-detect pad
                    want = w[0] == "tf2-insert"
                    if want:
                        q.cmd("blockdev-change-medium", {"device": "sd10", "filename": tf2, "format": "raw"})
                    else:
                        q.cmd("eject", {"device": "sd10"})
                    end = time.time() + 30
                    while q.get("tf2", "inserted") != want and time.time() < end:
                        time.sleep(0.1)
                    note("%s: %s" % (w[0], " ".join("%s=%s" % (n, show(q.get("tf2", n)))
                                                      for n in ("inserted", "insertions", "removals"))))
                elif w[0] == "battery-percent":
                    q.set("pmic", "battery-percent", int(w[1]))
                elif w[0] == "gpu-machine":
                    # the machine's "gpu" switch and whether the GPU model exists at all (it must not by default)
                    have = [x["name"] for x in q.cmd("qom-list", {"path": "/machine"})]
                    note("gpu-machine: gpu=%s mali=%s video-engine=%s" % (
                        show(q.cmd("qom-get", {"path": "/machine", "property": "gpu"})),
                        "present" if "mali" in have else "absent", "present" if "video-engine" in have else "absent"))
                elif w[0] == "gpu-menu":
                    # gpu=on: wait until the GPU model has rendered a frame (a frontend's draw calls executed) and
                    # the panel shows a frontend picture by the same rule as "await" (>= 3 colours, >= half the
                    # panel lit), at most w[1] seconds; then let a half-drawn frame finish
                    end = time.time() + float(w[1])
                    while time.time() < end:
                        if q.get("mali", "frames-rendered") > 0:
                            f = dict(x.split("=") for x in q.shot("%s.screen-gpuwait.png" % prefix)[0].split())
                            if int(f["colours"]) >= 3 and int(f["lit"].rstrip("%")) >= 50:
                                break
                        time.sleep(1)
                    time.sleep(3)
                    if os.path.exists("%s.screen-gpuwait.png" % prefix):
                        os.remove("%s.screen-gpuwait.png" % prefix)
                    note("gpu-menu: frames-rendered=%d" % q.get("mali", "frames-rendered"))
                elif w[0] == "gpu-shot":
                    line1, shots[w[1]] = q.shot("%s.screen-%s.png" % (prefix, w[1]))
                    note("shot %s: %s" % (w[1], line1))
                    # the picture the normal run of the same image took with gpu=off, when there is one: how
                    # much of the two is equal (reported; the clock in the picture and a later Mesa can differ)
                    other = prefix[:-len("-gpu")] + ".screen-menu.png" if prefix.endswith("-gpu") else ""
                    if os.path.exists(other):
                        try:
                            note("same %s gpu-off-menu: %s" % (w[1], same(shots[w[1]], read_png(other))))
                        except (ValueError, zlib.error, struct.error) as e:
                            note("same %s gpu-off-menu: unreadable (%s)" % (w[1], e))
                    else:
                        note("same %s gpu-off-menu: none" % w[1])
                elif w[0] == "content-shot":
                    # a program the guest started in a frontend (the 3D core's test program): let it run w[2]
                    # seconds, then save the panel picture; with gpu=on also how many frames the model rendered
                    # meanwhile, and how much of the picture equals the one the normal run (gpu=off) took
                    f0 = q.get("mali", "frames-rendered") if prefix.endswith("-gpu") else None
                    time.sleep(float(w[2]))
                    line1, shots[w[1]] = q.shot("%s.screen-%s.png" % (prefix, w[1]))
                    note("shot %s: %s" % (w[1], line1))
                    if f0 is not None:
                        note("frames %s: rendered=%d" % (w[1], q.get("mali", "frames-rendered") - f0))
                        other = prefix[:-len("-gpu")] + ".screen-%s.png" % w[1]
                        if os.path.exists(other):
                            try:
                                note("same %s gpu-off: %s" % (w[1], same(shots[w[1]], read_png(other))))
                            except (ValueError, zlib.error, struct.error) as e:
                                note("same %s gpu-off: unreadable (%s)" % (w[1], e))
                        else:
                            note("same %s gpu-off: none" % w[1])
                elif w[0] == "gpu-hang":
                    # test aid of the GPU model: the next chain the driver starts never finishes
                    q.set("mali", "hang-jobs", 1)
                elif w[0] == "headphones":
                    q.set("controls", "headphones", w[1] == "true")
                elif w[0] == "s2idle":
                    # Wake the sleeping guest with the power key. The kernel prints "PM: suspend entry" and then
                    # goes down without another word, so the key is pressed `wait` seconds after that line. Too
                    # early a press makes the kernel give up; the guest then tries again (a new entry line) and
                    # the wait doubles. "== ev: s2idle-done" before any press would be a wake without the key.
                    done, entry = "== ev: s2idle-done", "PM: suspend entry"
                    wait, presses, alone = 3.0, 0, 0
                    got = entry if entered else until((entry, done), 30)
                    entered = False
                    while got != done and presses < 6:
                        if until((done,), wait) == done:
                            alone = 1
                            break
                        q.tap("POWER", 600)
                        presses += 1
                        got = until((entry, done), 30)
                        wait *= 2
                    note("s2idle: presses=%d ended-without-key=%d" % (presses, alone or int(presses == 0)))
                note("did " + " ".join(w))
            except (RuntimeError, OSError, ValueError, IndexError, KeyError) as e:
                note("FAILED %s: %s" % (" ".join(w), e))
                if isinstance(e, OSError):
                    return
            if w[0] in ASKED:
                try:
                    answer()
                except (RuntimeError, OSError):
                    pass
        if not lines:
            time.sleep(0.2)
            if q is not None and not os.path.exists(qmp_path):
                return


# what `selftest` expects under /machine: the modelled blocks and the properties a test may set
# (bootrom, cpucfg and dramc are there when the machine starts without -kernel, as the self-test starts it)
PARTS = ["controls", "pio", "r-pio", "nmi", "pmic", "gpadc", "thermal", "sid", "rtc", "syscon", "ppu", "pwm",
         "display", "dma", "codec", "cpu[0]", "cpu[1]", "cpu[2]", "cpu[3]",
         "usb-otg", "ehci", "ohci", "crypto", "bt", "uart1-dw", "wlan", "tf2", "opp-guard", "video-engine",
         "bootrom", "cpucfg", "dramc"]
HOST_PROPS = {"controls": ["left-x", "left-y", "right-x", "right-y", "lid-closed", "power", "headphones"],
              "pmic": ["battery-percent", "battery-mv", "vbus", "battery-ma", "battery-mah"] + PROPS["rails"][1],
              "thermal": ["temperature"],
              "codec": ["starts", "frames", "late-max-us"],
              "pio": PROPS["leds"][1], "pwm": PROPS["vibration"][1],
              "tf2": ["inserted", "insertions", "removals"],
              "opp-guard": PROPS["guard"][1] + ["cpu-khz", "rail-uv", "required-uv", "undervolt", "undervolt-count",
                                                "above-table-count", "worst-deficit-uv", "opp-table"],
              "usb-otg": ["host", "host-port-always", "gadget", "bus-resets", "fifo-written"],
              "crypto": PROPS["crypto"][1],
              "bt": PROPS["bt"][1] + ["enable-stuck-low", "boot-ms", "baud-switch-us", "rom-version", "crc",
                                      "device-wake", "last-opcode", "data-packets"],
              "wlan": PROPS["wlan"][1] + ["debug"],
              "video-engine": PROPS["ve"][1] + ["h264-last-slice"]}
MACHINE_PROPS = ["audiodev", "bluetooth", "wifi", "gpu"]
# /machine/mali exists only with -M rg34xxsp,gpu=on: the self-test starts the machine a second time for it
GPU_PROPS = PROPS["mali"][1] + ["pages-walked", "as-updates", "id-reads", "last-rt-base", "last-rt-word1",
                                "last-clear-pixel", "census", "last-position", "render"]


def selftest(qemu):
    import subprocess, tempfile
    bad = []
    with tempfile.TemporaryDirectory() as d:
        sock = os.path.join(d, "qmp")

        def start(machine):
            if os.path.exists(sock):
                os.remove(sock)
            proc = subprocess.Popen([qemu, "-M", machine, "-m", "2G", "-S", "-display", "none",
                                     "-qmp", "unix:%s,server=on,wait=off" % sock])
            for _ in range(100):
                if os.path.exists(sock) or proc.poll() is not None:
                    break
                time.sleep(0.1)
            return proc

        p = start("rg34xxsp")
        try:
            q = Qmp(sock)
            names = lambda path: [x["name"] for x in q.cmd("qom-list", {"path": path})]
            have = names("/machine")
            bad += ["no /machine/" + n for n in PARTS if n not in have]
            # the GPU model is off by default: no object, and the machine says so
            if "mali" in have:
                bad.append("/machine/mali exists without gpu=on")
            if "gpu" in have and q.cmd("qom-get", {"path": "/machine", "property": "gpu"}) is not False:
                bad.append("machine property gpu is not false by default")
            ctl = names("/machine/controls") if "controls" in have else []
            # every control of the table has its pad property, named after the Linux button
            pads = {"UP": "dpad-up", "DOWN": "dpad-down", "LEFT": "dpad-left", "RIGHT": "dpad-right",
                    "VOLUP": "vol-up", "VOLDOWN": "vol-down"}
            want = [pads.get(c[0], "btn-" + c[0].lower()) for c in CONTROLS] + HOST_PROPS["controls"]
            bad += ["no controls." + n for n in want if n not in ctl]
            bad += ["no machine property " + n for n in MACHINE_PROPS if n not in have]
            for obj in HOST_PROPS:
                if obj == "controls":
                    continue
                props = names("/machine/" + obj) if obj in have else []
                bad += ["no %s.%s" % (obj, n) for n in HOST_PROPS[obj] if n not in props]
            if not bad:
                for obj, prop, val in (("pmic", "battery-percent", 42), ("thermal", "temperature", 71000),
                                       ("controls", "lid-closed", True), ("controls", "left-x", 4095),
                                       ("codec", "late-max-us", 7), ("controls", "headphones", True),
                                       ("pmic", "battery-ma", -1000), ("usb-otg", "host", False),
                                       ("bt", "enable-stuck-low", True)):
                    q.set(obj, prop, val)
                    got = q.cmd("qom-get", {"path": "/machine/" + obj, "property": prop})
                    if got != val:
                        bad.append("%s.%s reads %r after setting %r" % (obj, prop, got, val))
                # the H.264 decoder of the video engine: nothing decoded, nothing refused, every tool count at 0
                ve = lambda n: q.get("video-engine", n)
                if any(ve("h264-" + n) != 0 for n in ("finished", "unsupported", "slices-cavlc", "slices-cabac",
                                                       "mb-intra", "mb-p", "mb-b", "mb-skip", "mb-pcm")):
                    bad.append("a video-engine.h264-* counter is not 0 before the guest runs")
                tools = dict(x.split("=") for x in ve("h264-tools").split())
                if len(tools) != 12 or any(v != "0" for v in tools.values()) or "transform-beyond-16-bit" not in tools:
                    bad.append("video-engine.h264-tools is not 12 counts of 0: %r" % ve("h264-tools"))
                if ve("h264-last-error") != "" or ve("h264-last-unsupported") != "":
                    bad.append("video-engine.h264-last-error or h264-last-unsupported is not empty")
                line, pic = q.shot(os.path.join(d, "s.png"))
                if pic[:2] != (720, 480):
                    bad.append("the panel console is %dx%d, not 720x480" % pic[:2])
            q.cmd("quit")
        except (OSError, RuntimeError) as e:
            bad.append("QMP: %s" % e)
        finally:
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()
        # second start, with the GPU model: the object, its counters and its one writable test property
        p = start("rg34xxsp,gpu=on")
        try:
            q = Qmp(sock)
            names = lambda path: [x["name"] for x in q.cmd("qom-list", {"path": path})]
            have = names("/machine")
            if "mali" not in have:
                bad.append("no /machine/mali with gpu=on")
            elif q.cmd("qom-get", {"path": "/machine", "property": "gpu"}) is not True:
                bad.append("machine property gpu is not true with gpu=on")
            else:
                props = names("/machine/mali")
                bad += ["no mali.%s (gpu=on)" % n for n in GPU_PROPS if n not in props]
                q.set("mali", "hang-jobs", 1)
                if q.get("mali", "hang-jobs") != 1:
                    bad.append("mali.hang-jobs does not read 1 after setting 1")
                # the renderer is on with gpu=on (device property "render"), and nothing has been drawn yet
                if q.get("mali", "render") is not True:
                    bad.append("mali.render is not true with gpu=on")
                for n in ("draws-executed", "frames-rendered", "unknown-opcodes", "depth-tests-passed",
                          "stencil-tests-passed", "primitives-clipped", "mip-level-max", "frame-shaders-recognised",
                          "frame-shaders-unknown", "lane-ops-approx", "zs-unsupported"):
                    if q.get("mali", n) != 0:
                        bad.append("mali.%s is not 0 before the guest runs" % n)
                if any(q.get("mali", n) != "" for n in ("unknown-opcode-list", "last-drop", "frame-ms-max-what")):
                    bad.append("mali.unknown-opcode-list, last-drop or frame-ms-max-what is not empty before the "
                               "guest runs")
            q.cmd("quit")
        except (OSError, RuntimeError) as e:
            bad.append("QMP (gpu=on): %s" % e)
        finally:
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()
    for b in bad:
        print("FAIL:", b)
    print("selftest: %d blocks, %d controls, %d host properties and the 720x480 console; with gpu=on the GPU "
          "model and its %d properties: %s"
          % (len(PARTS), len(CONTROLS) + 1, sum(len(v) for v in HOST_PROPS.values()) + len(MACHINE_PROPS),
             len(GPU_PROPS), "FAILED" if bad else "ok"))
    sys.exit(1 if bad else 0)


def main(a):
    if len(a) >= 4 and a[1] == "key":
        Qmp(a[2]).tap(a[3], int(a[4]) if len(a) > 4 else 150)
    elif len(a) == 6 and a[1] == "set":
        Qmp(a[2]).set(a[3], a[4], json.loads(a[5]))
    elif len(a) == 4 and a[1] == "shot":
        print(Qmp(a[2]).shot(a[3])[0])
    elif len(a) in (5, 6) and a[1] == "tone":
        print(tone(a[2], int(a[3]), int(a[4]), int(a[5]) if len(a) == 6 else 1000))
    elif len(a) == 3 and a[1] == "expect":
        if a[2] == "keys":
            print(",".join("%s:%x=%d" % (dev, code, v) for _n, _k, dev, code in CONTROLS for v in (1, 0)))
        elif a[2] == "sticks":
            print(",".join("pad:%x=%d" % (AXIS_CODE[p], axis_value(p, v)) for p, v in STICKS))
        else:
            print("lid:0=1,lid:0=0")    # SW_LID = 0: closed, then open
    elif len(a) in (6, 7) and a[1] == "watch":
        watch(a[2], a[3], a[4], a[5], a[6] if len(a) == 7 else None)
    elif len(a) == 4 and a[1] == "same":
        print(same(read_png(a[2]), read_png(a[3])))
    elif len(a) == 3 and a[1] == "selftest":
        selftest(a[2])
    else:
        sys.exit("usage: h700ctl.py key|set|shot|tone|expect|same|watch|selftest ... (see the header of this file)")


if __name__ == "__main__":
    main(sys.argv)
