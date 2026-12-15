#!/usr/bin/env python3
"""Sends one shell command to the QNX target's serial console (root shell) and prints the reply.
Fallback channel when ssh is unavailable. Usage (inside WSL): serial_cmd.py "uname -a" [wait_s]"""
import socket, sys, time

SOCK = "/tmp/tw_serial.sock"
cmd = sys.argv[1]
wait = float(sys.argv[2]) if len(sys.argv) > 2 else 2.0
marker = "__TW_DONE__"

s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(SOCK)
s.settimeout(0.3)
s.sendall(f"\n{cmd}; echo {marker}\n".encode())
buf, end = b"", time.time() + wait
while time.time() < end:
    try:
        chunk = s.recv(65536)
        if chunk:
            buf += chunk
            if buf.count(marker.encode()) >= 2:
                break
    except socket.timeout:
        pass
s.close()
print(buf.decode(errors="replace"))
