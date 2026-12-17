#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 The ReduxOS project
"""Write a panel-mipi firmware file that carries one display timing and a do-nothing init stream.

Usage: mkpanel.py OUT [--width 720] [--height 480] [--refresh 60]

For the rg34xxsp QEMU machine: the kernel's panel driver (drivers/gpu/drm/panel/panel-mipi.c, patchwork
series 937983 v2 patch 3, plus ReduxOS kernel/patches-display/0001) asks the firmware loader for
`panels/<first compatible>.panel`, on this board `panels/anbernic,rg34xx-sp-panel.panel`, and fails to
probe without a file that holds at least one timing. This tool makes such a file for the virtual panel.

Where every number comes from:
  * the byte layout: the structs and the parser of panel-mipi.c (cited field by field below; line numbers
    are those of the file as the patch creates it);
  * the blanking: the CVT reduced-blanking arithmetic of Linux drm_cvt_mode()
    (drivers/gpu/drm/drm_modes.c:623-824 at torvalds/linux 97d73c8), a generic VESA formula;
  * the pixel clock: htotal * vtotal * refresh / 1000, the formula panel-mipi.c itself uses for a timing
    that gives no clock (panel_mipi_add_mode(), :827-828, there with 60 Hz).
Nothing is taken from any stock panel file, device tree or init sequence. The timing is therefore NOT the
real panel's; a virtual panel has no blanking to honour. The init stream is DCS NOPs only.
Python 3 standard library only. Desk work: not run against hardware.
"""

import argparse
import struct
import sys

# panel-mipi.c:90-93 `panel_firmware_magic[15]`: "PANEL-FIRMWARE" and a NUL
MAGIC = b"PANEL-FIRMWARE\x00"
# panel-mipi.c:95-98 `struct panel_firmware_header`: u8 magic[15]; u8 file_format_version ("must be 1",
# checked at :472)
HEADER = struct.Struct(">15sB")
# panel-mipi.c:100-119 `struct panel_firmware_config` (__packed, "The values are in big-endian", :52):
#   u16 width_mm, height_mm; u16 rotation; u8 _reserved_1[2]; u8 _reserved_2[8];
#   u16 reset_delay, init_delay, sleep_delay, backlight_delay; u16 _reserved_3[4];
#   u16 dsi_lanes; u16 dsi_format; u32 dsi_mode_flags; u32 bus_flags; u8 _reserved_4[2];
#   u8 preferred_timing; u8 num_timings
CONFIG = struct.Struct(">HHH2x8xHHHH8xHHII2xBB")
# panel-mipi.c:121-136 `struct panel_firmware_panel_timing` (__packed, big-endian):
#   u16 hactive, hfp, hslen, hbp; u16 vactive, vfp, vslen, vbp; u32 dclk (kHz); u32 flags; u8 _reserved_1[8]
TIMING = struct.Struct(">HHHHHHHHII8x")
assert (HEADER.size, CONFIG.size, TIMING.size) == (16, 48, 32)

# include/uapi/drm/drm_mode.h:57-60
DRM_MODE_FLAG_PHSYNC = 1 << 0
DRM_MODE_FLAG_NVSYNC = 1 << 3
# include/drm/drm_connector.h:732 `DRM_BUS_FLAG_DE_HIGH = BIT(1)`
DRM_BUS_FLAG_DE_HIGH = 1 << 1

# drm_cvt_mode() constants, drivers/gpu/drm/drm_modes.c:627-637 and :772-778
HV_FACTOR = 1000
CVT_MIN_V_BPORCH = 6
CVT_RB_MIN_VBLANK = 460     # microseconds
CVT_RB_H_SYNC = 32
CVT_RB_H_BLANK = 160
CVT_RB_VFPORCH = 3


def cvt_rb_timing(width, height, refresh):
    """Blanking for width x height at refresh Hz: the reduced-blanking branch of drm_cvt_mode()."""
    # drm_modes.c:695-707 "Determine VSync Width from aspect ratio"
    if height % 3 == 0 and height * 4 // 3 == width:
        vsync = 4
    elif height % 9 == 0 and height * 16 // 9 == width:
        vsync = 5
    elif height % 10 == 0 and height * 16 // 10 == width:
        vsync = 6
    elif height % 4 == 0 and height * 5 // 4 == width:
        vsync = 7
    elif height % 9 == 0 and height * 15 // 9 == width:
        vsync = 7
    else:
        vsync = 10      # "custom": 720x480 is 3:2
    # :782-785 "8. Estimate Horizontal period" (no margins, not interlaced)
    hperiod = (HV_FACTOR * 1000000 - CVT_RB_MIN_VBLANK * HV_FACTOR * refresh) // (height * refresh)
    if hperiod <= 0:
        raise ValueError("refresh rate too high for the CVT reduced-blanking formula")
    # :787-790 "9. Find number of lines in vertical blanking", "10. Check if vertical blanking is sufficient"
    vbilines = max(CVT_RB_MIN_VBLANK * HV_FACTOR // hperiod + 1, CVT_RB_VFPORCH + vsync + CVT_MIN_V_BPORCH)
    # :794-800: htotal = hdisplay + H_BLANK; hsync_end = hdisplay + H_BLANK / 2; hsync_start = hsync_end -
    # H_SYNC; vsync_start = vdisplay + VFPORCH; vsync_end = vsync_start + vsync. Unlike drm_cvt_mode() the
    # width is not rounded down to a multiple of 8 (:665): the panel is exactly `width` wide.
    hbp = CVT_RB_H_BLANK // 2
    hfp = CVT_RB_H_BLANK - hbp - CVT_RB_H_SYNC
    vfp = CVT_RB_VFPORCH
    vbp = vbilines - vfp - vsync
    return {"hactive": width, "hfp": hfp, "hslen": CVT_RB_H_SYNC, "hbp": hbp,
            "vactive": height, "vfp": vfp, "vslen": vsync, "vbp": vbp}


def build(width, height, refresh, nops=8):
    t = cvt_rb_timing(width, height, refresh)
    htotal = t["hactive"] + t["hfp"] + t["hslen"] + t["hbp"]
    vtotal = t["vactive"] + t["vfp"] + t["vslen"] + t["vbp"]
    # panel_mipi_firmware_read_modes() :854 `mode->clock = be32_to_cpu(timings->dclk)`, in kHz. The value is
    # the driver's own fallback formula (panel_mipi_add_mode() :827-828) with `refresh` in place of 60.
    dclk = htotal * vtotal * refresh // 1000
    # :866 `mode->flags = be32_to_cpu(timings->flags)`. +hsync -vsync is what drm_cvt_mode() gives a
    # reduced-blanking mode (drm_modes.c:816-818).
    flags = DRM_MODE_FLAG_PHSYNC | DRM_MODE_FLAG_NVSYNC

    header = HEADER.pack(MAGIC, 1)
    config = CONFIG.pack(
        0, 0,   # width_mm, height_mm (:407-408 -> display_info, :655-656): 0 = size not known
        0,      # rotation (:410-421): must be 0, 90, 180 or 270, else probe fails with -EINVAL
        0,      # reset_delay ms (:424; msleep in panel_mipi_prepare() :568): no panel to wait for
        0,      # init_delay ms (:425; :572)
        0,      # sleep_delay ms (:426; :592)
        0,      # backlight_delay ms (:427; panel_mipi_enable() :537)
        0,      # dsi_lanes: read only by panel_mipi_dsi_probe() (:1047), not on the SPI path
        0,      # dsi_format (:1048), DSI only
        0,      # dsi_mode_flags (:1049), DSI only
        DRM_BUS_FLAG_DE_HIGH,   # bus_flags (:429 -> display_info.bus_flags :657): data enable active high
        0,      # preferred_timing (:884): index of the timing marked DRM_MODE_TYPE_PREFERRED
        1)      # num_timings (:483-484, :882): exactly one
    timing = TIMING.pack(t["hactive"], t["hfp"], t["hslen"], t["hbp"],
                         t["vactive"], t["vfp"], t["vslen"], t["vbp"], dclk, flags)
    # The init-command stream is everything after the timings (:483-484, :501-502). Each instruction is a
    # length byte and then that many bytes: the DCS command and its parameters (panel_mipi_write_commands(),
    # panel_mipi_validate_commands() :303-326). The virtual panel needs no initialisation, so the stream is
    # `nops` copies of [1, MIPI_DCS_NOP] (include/video/mipi_display.h: MIPI_DCS_NOP = 0x00), a standard
    # command that does nothing. They are there only because the image's reduxos-panel-install refuses a
    # file shorter than 112 bytes (a real file always carries init commands); 8 NOPs make 96 + 16 = 112.
    commands = bytes([1, 0x00]) * nops
    return header + config + timing + commands


def parse_like_driver(blob):
    """Walk the file the way panel-mipi.c does and return the mode it would add, or raise ValueError."""
    # panel_mipi_load_firmware() :458, :465, :472, :480-490
    if len(blob) < HEADER.size:
        raise ValueError("file size is too small")
    magic, version = HEADER.unpack_from(blob, 0)
    if magic != MAGIC:
        raise ValueError("bad magic")
    if version != 1:
        raise ValueError("version is not supported")
    if len(blob) < HEADER.size + CONFIG.size:
        raise ValueError("no config")   # the driver reads num_timings before its size check; never go there
    (_w_mm, _h_mm, rotation, _rst, _init, _slp, _bl, _lanes, _fmt, _mflags, bus_flags, preferred,
     num_timings) = CONFIG.unpack_from(blob, HEADER.size)
    command_offset = HEADER.size + CONFIG.size + num_timings * TIMING.size
    if len(blob) < command_offset:
        raise ValueError("file size is too small for the timings")
    # panel_mipi_validate_commands() :303-326 and panel_mipi_load_commands() :338
    data = blob[command_offset:]
    i = 0
    while i < len(data):
        inst = data[i]
        length = inst & 0x7f
        if inst & 0x80 and length:
            raise ValueError("reserved command byte")
        if i + 1 + length > len(data):
            break
        i += 1 + length
    if i != len(data):
        raise ValueError("malformed command sequence")
    # panel_mipi_read_firmware() :410-421
    if rotation not in (0, 90, 180, 270):
        raise ValueError("invalid rotation")
    # panel_mipi_probe_modes() :882-894 with panel_mipi_firmware_read_modes() :839-870
    modes = []
    for n in range(num_timings):
        (hactive, hfp, hslen, hbp, vactive, vfp, vslen, vbp, dclk,
         flags) = TIMING.unpack_from(blob, HEADER.size + CONFIG.size + n * TIMING.size)
        if not hactive or not vactive:
            continue
        mode = {"clock": dclk, "hdisplay": hactive, "hsync_start": hactive + hfp,
                "hsync_end": hactive + hfp + hslen, "htotal": hactive + hfp + hslen + hbp,
                "vdisplay": vactive, "vsync_start": vactive + vfp, "vsync_end": vactive + vfp + vslen,
                "vtotal": vactive + vfp + vslen + vbp, "flags": flags, "preferred": preferred == n,
                "bus_flags": bus_flags}
        if not mode["clock"]:
            mode["clock"] = mode["htotal"] * mode["vtotal"] * 60 // 1000     # panel_mipi_add_mode() :827-828
        modes.append(mode)
    if not modes:
        raise ValueError("No modes defined")
    if len(modes) != 1:
        raise ValueError("more than one mode")
    mode = modes[0]
    # The RGB encoder must accept the mode: drivers/gpu/drm/sun4i/sun4i_rgb.c sun4i_rgb_mode_valid() :67-106
    # (the clock is not checked when a panel is attached, :114-117)
    hsync = mode["hsync_end"] - mode["hsync_start"]
    vsync = mode["vsync_end"] - mode["vsync_start"]
    if not 1 <= hsync <= 0x3ff or not 1 <= vsync <= 0x3ff:
        raise ValueError("sync width out of range for sun4i_rgb_mode_valid()")
    if not 1 <= mode["hdisplay"] <= 0x7ff or not 1 <= mode["htotal"] <= 0xfff:
        raise ValueError("horizontal size out of range for sun4i_rgb_mode_valid()")
    if not 1 <= mode["vdisplay"] <= 0x7ff or not 1 <= mode["vtotal"] <= 0xfff:
        raise ValueError("vertical size out of range for sun4i_rgb_mode_valid()")
    return mode


def main(argv=None):
    ap = argparse.ArgumentParser(description="Write a one-timing panel-mipi firmware file with a do-nothing init stream.")
    ap.add_argument("out", metavar="OUT", help="file to write, e.g. 'anbernic,rg34xx-sp-panel.panel'")
    ap.add_argument("--width", type=int, default=720, help="active pixels per line (default 720)")
    ap.add_argument("--height", type=int, default=480, help="active lines (default 480)")
    ap.add_argument("--refresh", type=int, default=60, help="frame rate in Hz (default 60)")
    ap.add_argument("--nops", type=int, default=8, help="DCS NOP commands in the init stream (default 8)")
    args = ap.parse_args(argv)

    if not 1 <= args.width <= 0x7ff or not 1 <= args.height <= 0x7ff or not 1 <= args.refresh <= 240:
        ap.error("width and height must be 1..2047 and refresh 1..240")
    try:
        blob = build(args.width, args.height, args.refresh, max(0, min(args.nops, 1024)))
        mode = parse_like_driver(blob)
    except (ValueError, struct.error) as exc:
        print("mkpanel: cannot build a valid file: %s" % exc, file=sys.stderr)
        return 1
    if (mode["hdisplay"], mode["vdisplay"]) != (args.width, args.height):
        print("mkpanel: internal error: the file does not parse back to the requested size", file=sys.stderr)
        return 1
    with open(args.out, "wb") as f:
        f.write(blob)
    rate = mode["clock"] * 1000.0 / (mode["htotal"] * mode["vtotal"])
    # the same fields as the driver's "Modeline ... added" message (DRM_MODE_FMT)
    print("%s: %d bytes, mode \"%dx%d\": %d %d %d %d %d %d %d %d %d flags 0x%x, bus_flags 0x%x, %.3f Hz" % (
        args.out, len(blob), mode["hdisplay"], mode["vdisplay"], mode["clock"],
        mode["hdisplay"], mode["hsync_start"], mode["hsync_end"], mode["htotal"],
        mode["vdisplay"], mode["vsync_start"], mode["vsync_end"], mode["vtotal"],
        mode["flags"], mode["bus_flags"], rate))
    return 0


if __name__ == "__main__":
    sys.exit(main())
