#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
# vpad — virtual RG34XX-SP controls for the QEMU smoke test (in the guest; Python standard library only).
# Injected into a COPY of the image by qemu-test.sh, never shipped. Creates, through /dev/uinput, the five
# input devices the handheld's mainline kernel creates, with the same names, key codes and axes:
#   gpio-keys-gamepad  17 keys (kernel/dts ...-redux.dts, image/rootfs/etc/interception/reduxos-gamepad.yaml)
#   adc-joystick       ABS_X/Y/RX/RY 0..4096, fuzz/flat 32 (same sources)
#   gpio-keys-volume   KEY_VOLUMEUP/KEY_VOLUMEDOWN (docs/hardware/input.md)
#   gpio-keys-lid      SW_LID (docs/hardware/input.md)
#   axp20x-pek         KEY_POWER (docs/hardware/input.md)
# and the Redux menu opens them by name, as on the device. The H700 GPIO, GPADC and analog mux are not modelled.
# Buttons and sticks: udevmon never grabs a uinput-made device (interception-tools v0.6.8 udevmon.cpp L437-439
# and L488-490 skip everything under /sys/devices/virtual/input/, so its own output cannot loop back in). vpad
# therefore stands in for the image's `interception -g $DEVNODE` step and writes button and stick events into
# the image's own mux (`mux -o reduxos-gamepad`, /etc/interception/udevmon.yaml); udevmon's `mux -i | uinput`
# job turns them into "ReduxOS Gamepad" events, which is the device the menu reads. Not covered here: the grab
# of the two real source devices (needs kernel devices that are not virtual: the device, or a modelled H700).
# Commands, one per line, on the FIFO /run/vpad (written by guest-check):
#   tap NAME [MS]    press and release a key (NAME: A B X Y L1 R1 L2 R2 SELECT START MENU L3 R3 UP DOWN LEFT
#                    RIGHT VOLUP VOLDOWN POWER), held MS milliseconds (default 120)
#   axis NAME VALUE  move a stick axis (LX LY RX RY) to VALUE (0..4096, centre 2048) and leave it there
#   flick NAME VALUE [MS]  move a stick axis to VALUE for MS milliseconds (default 120), then back to centre
#   lid 0|1          open / close the lid
import fcntl, os, struct, subprocess, sys, time

EV_SYN, EV_KEY, EV_ABS, EV_SW = 0, 1, 3, 5
BTN = {"B": 0x130, "A": 0x131, "X": 0x133, "Y": 0x134, "L1": 0x136, "R1": 0x137, "L2": 0x138, "R2": 0x139,
       "SELECT": 0x13a, "START": 0x13b, "MENU": 0x13c, "L3": 0x13d, "R3": 0x13e,
       "UP": 0x220, "DOWN": 0x221, "LEFT": 0x222, "RIGHT": 0x223}
VOL = {"VOLUP": 115, "VOLDOWN": 114}
PWR = {"POWER": 116}
AXES = {"LX": 0x00, "LY": 0x01, "RX": 0x03, "RY": 0x04}
SW_LID = 0x00

# linux/uinput.h at the ReduxOS kernel pin (97d73c8): _IOW('U', n, size)
UI_SET_EVBIT, UI_SET_KEYBIT, UI_SET_ABSBIT, UI_SET_SWBIT = 0x40045564, 0x40045565, 0x40045567, 0x4004556d
UI_DEV_SETUP, UI_ABS_SETUP, UI_DEV_CREATE = 0x405c5503, 0x401c5504, 0x5501
BUS_HOST = 0x19


def make(name, keys=(), axes=(), switches=()):
    fd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
    if keys:
        fcntl.ioctl(fd, UI_SET_EVBIT, EV_KEY)
        for k in keys:
            fcntl.ioctl(fd, UI_SET_KEYBIT, k)
    if axes:
        fcntl.ioctl(fd, UI_SET_EVBIT, EV_ABS)
        for a in axes:
            fcntl.ioctl(fd, UI_SET_ABSBIT, a)
            # struct uinput_abs_setup: u16 code, pad, input_absinfo {value, min, max, fuzz, flat, resolution}
            fcntl.ioctl(fd, UI_ABS_SETUP, struct.pack("HH6i", a, 0, 2048, 0, 4096, 32, 32, 0))
    if switches:
        fcntl.ioctl(fd, UI_SET_EVBIT, EV_SW)
        for s in switches:
            fcntl.ioctl(fd, UI_SET_SWBIT, s)
    # struct uinput_setup: input_id {bustype, vendor, product, version}, char name[80], u32 ff_effects_max
    fcntl.ioctl(fd, UI_DEV_SETUP, struct.pack("4H80sI", BUS_HOST, 0, 0, 1, name.encode(), 0))
    fcntl.ioctl(fd, UI_DEV_CREATE)
    return fd


def emit(fd, etype, code, value):
    """One event + SYN_REPORT, as struct input_event (64-bit: two longs, u16 type, u16 code, s32 value)."""
    t = time.time()
    sec, usec = int(t), int((t % 1) * 1e6)
    os.write(fd, struct.pack("qqHHi", sec, usec, etype, code, value) + struct.pack("qqHHi", sec, usec, EV_SYN, 0, 0))


def open_mux(name="reduxos-gamepad"):
    """The write end of the image's mux, as `interception -g ... | mux -o NAME` has it (mux.cpp OUTPUT_MODE reads
    struct input_event from stdin). The queue exists once udevmon ran its CMD; wait_pad() waited for that."""
    p = subprocess.Popen(["mux", "-o", name], stdin=subprocess.PIPE)
    time.sleep(0.5)
    if p.poll() is not None:
        raise RuntimeError(f"mux -o {name} exited with {p.returncode}")
    return p


def wait_pad(timeout=60):
    """Wait for udevmon's "ReduxOS Gamepad" (its mux queue and uinput job are then up)."""
    end = time.time() + timeout
    while time.time() < end:
        if "ReduxOS Gamepad" in open("/proc/bus/input/devices").read():
            return True
        time.sleep(0.5)
    return False


def notify_ready():
    """Tell systemd (Type=notify), so tty1's session (the menu) starts after the devices and the pad exist."""
    addr = os.environ.get("NOTIFY_SOCKET")
    if addr:
        import socket
        s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        s.connect("\0" + addr[1:] if addr.startswith("@") else addr)
        s.send(b"READY=1")
        s.close()


def main():
    pad = make("gpio-keys-gamepad", keys=BTN.values())
    sticks = make("adc-joystick", axes=AXES.values())
    vol = make("gpio-keys-volume", keys=VOL.values())
    lid = make("gpio-keys-lid", switches=[SW_LID])
    pek = make("axp20x-pek", keys=PWR.values())
    fifo = "/run/vpad"
    if not os.path.exists(fifo):
        os.mkfifo(fifo, 0o600)
    merged = wait_pad()
    mux = open_mux() if merged else None
    notify_ready()
    print(f"vpad: 5 devices created; pad={'mux' if mux else 'missing'}; commands on /run/vpad", flush=True)
    if mux:     # buttons and sticks go where the grabbed sources' events go on the device
        pad = sticks = mux.stdin.fileno()
    while True:
        with open(fifo) as f:   # blocks until a writer opens it; EOF when the writer closes
            for line in f:
                w = line.split()
                try:
                    if w[0] == "tap":
                        n = w[1].upper()
                        fd = pad if n in BTN else vol if n in VOL else pek
                        code = {**BTN, **VOL, **PWR}[n]
                        emit(fd, EV_KEY, code, 1)
                        time.sleep((int(w[2]) if len(w) > 2 else 120) / 1000)
                        emit(fd, EV_KEY, code, 0)
                    elif w[0] == "axis":
                        emit(sticks, EV_ABS, AXES[w[1].upper()], int(w[2]))
                    elif w[0] == "flick":
                        emit(sticks, EV_ABS, AXES[w[1].upper()], int(w[2]))
                        time.sleep((int(w[3]) if len(w) > 3 else 120) / 1000)
                        emit(sticks, EV_ABS, AXES[w[1].upper()], 2048)
                    elif w[0] == "lid":
                        emit(lid, EV_SW, SW_LID, int(w[1]))
                    else:
                        raise KeyError(w[0])
                    print("vpad:", " ".join(w), flush=True)
                except (IndexError, KeyError, ValueError) as e:
                    print(f"vpad: bad command {line.strip()!r}: {e}", file=sys.stderr, flush=True)


if __name__ == "__main__":
    main()
