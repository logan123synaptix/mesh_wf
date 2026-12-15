"""PC side of the socket probe (sx_sockprobe.c). Accepts every connection and keeps it open.
Run: python sockprobe_listener.py        (port 9100, same as SOCKPROBE_TARGET_PORT; Ctrl+C to stop)
Allow the port in the Windows firewall for the private network if the board cannot connect."""
import socket
import sys
import time

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 9100

srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("0.0.0.0", PORT))
srv.listen(16)
print("listening on port %d" % PORT, flush=True)
held = []
try:
    while True:
        c, addr = srv.accept()
        held.append(c)
        print("%s accepted #%d from %s:%d" % (time.strftime("%H:%M:%S"), len(held), addr[0], addr[1]), flush=True)
except KeyboardInterrupt:
    print("stopped, %d connection(s) were accepted" % len(held))