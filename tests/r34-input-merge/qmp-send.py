#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Host side of tests/r34-input-merge: wait for R34READY on the guest console, then send a key and two
# absolute-axis values through QMP input-send-event.
import socket, json, sys, time
log, sock = sys.argv[1], sys.argv[2]
for _ in range(1800):
    try:
        if b"R34READY" in open(log, 'rb').read(): break
    except FileNotFoundError: pass
    time.sleep(0.5)
s = socket.socket(socket.AF_UNIX); s.connect(sock); f = s.makefile('rw')
def cmd(c, a=None):
    f.write(json.dumps({"execute": c, **({"arguments": a} if a else {})}) + "\n"); f.flush()
    while True:
        r = json.loads(f.readline())
        if "return" in r or "error" in r: return r
f.readline(); cmd("qmp_capabilities")
for down in (True, False):
    print(cmd("input-send-event", {"events": [{"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": "a"}}}]}))
    time.sleep(0.3)
print(cmd("input-send-event", {"events": [{"type": "abs", "data": {"axis": "x", "value": 30000}}, {"type": "abs", "data": {"axis": "y", "value": 1000}}]}))
