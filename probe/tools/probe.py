"""Send commands to LOD Probe (the in-game socket) and print the replies.

    python probe.py where
    python probe.py "refs lodlite.esp 20000" "shot test"
    python probe.py --wait 1.5 "cam 20000 -10000 -2000 10 45" "shot view1"

Each argument is one command; --wait N sleeps N seconds between commands (lets a frame render after a
camera move). The port comes from data/LodProbe.ini (iPort), default 27783.
"""
import json
import socket
import sys
import time


def main() -> int:
    args = sys.argv[1:]
    wait = 0.0
    port = 27783
    while args and args[0].startswith("--"):
        if args[0] == "--wait":
            wait = float(args[1])
        elif args[0] == "--port":
            port = int(args[1])
        args = args[2:]
    if not args:
        print(__doc__)
        return 1
    try:
        sock = socket.create_connection(("127.0.0.1", port), timeout=70)
    except OSError as e:
        print(json.dumps({"error": f"cannot connect to 127.0.0.1:{port} ({e}); is the game running with LOD Probe?"}))
        return 2
    reader = sock.makefile("r", encoding="utf-8", newline="\n")
    for i, command in enumerate(args):
        if i and wait:
            time.sleep(wait)
        sock.sendall((command + "\n").encode("utf-8"))
        line = reader.readline()
        try:
            print(json.dumps(json.loads(line), indent=1))
        except json.JSONDecodeError:
            print(line.rstrip())
    sock.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
