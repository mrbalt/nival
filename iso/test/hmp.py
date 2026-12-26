#!/usr/bin/env python3
"""hmp.py SOCKET COMMAND...: sends commands to a virtual PC's monitor"""
import socket, sys, time
s = socket.socket(socket.AF_UNIX); s.settimeout(5); s.connect(sys.argv[1]); time.sleep(.2); s.recv(65536)
for c in sys.argv[2:]:
    s.sendall(c.encode() + b"\n"); time.sleep(.6); print(s.recv(65536).decode(errors="replace"))
