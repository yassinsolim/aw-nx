#!/usr/bin/env python3
"""What of the Switch's remote access answers, seen from the PC, and what to do about the rest.

  nxhealth.py                          ping, sys-botbase 6000, sys-ftpd 5000, nxdev 5555, nxrescue 5556, the
                                       console's USB serial (Windows, cable plugged in), and a verdict
                                       (exit 0: 6000 and 5000 answer)
  nxhealth.py wait 6000,5000 [-t 600]  one blocking wait until the ports named answer
  nxhealth.py rescue ping|status       nxrescue (switch/dev/nxrescue, started from nxdev): is it there,
                                       which of sys-botbase and sys-ftpd run, the system's free memory
  nxhealth.py rescue restart sys-botbase|sys-ftpd

Every port is tried with a real socket and the service's own first exchange. Never test these ports
with bash's /dev/tcp: Git Bash and MSYS bash on Windows have no /dev/tcp, `exec 3<>/dev/tcp/host/port`
fails for every port there, and a check built on it reads "closed" whatever the console does. Port
28280 (the Homebrew Menu's netloader) is never touched: it takes any connection for nxlink's. Nor is
SysDVR's 6666: one bare connection and it stops listening.

Nothing here restarts the console, and nothing should: a restart from software can go past the modchip
into the stock firmware (2 Dec 2026), where none of these services exist and only a hand on the console
helps. Over USB that state shows as the console's own serial number instead of Atmosphere's blanked
XAW00000000000.
"""
import argparse
import os
import socket
import subprocess
import sys
import time

HOST = os.environ.get("NX_HOST", "192.168.1.242")
PORTS = {6000: "sys-botbase", 5000: "sys-ftpd", 5555: "nxdev", 5556: "nxrescue"}
BLANKED = "XAW00000000000"


def ping(host, timeout=1.5):
    """Milliseconds of one echo, or None."""
    if os.name == "nt":
        cmd = ["ping", "-n", "1", "-w", str(int(timeout * 1000)), host]
    else:
        cmd = ["ping", "-c", "1", "-W", str(max(1, int(timeout))), host]
    try:
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout + 5).stdout
    except (OSError, subprocess.TimeoutExpired):
        return None
    for word in out.replace("<", "=").split():
        if word.lower().startswith("time=") and "TTL" in out.upper():
            try:
                return float(word[5:].rstrip("ms"))
            except ValueError:
                return None
    return None


def usb_serials():
    """Serial numbers of the Nintendo Switch devices (057E:2000) Windows sees right now; None elsewhere."""
    if os.name != "nt":
        return None
    ps = ("Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like 'USB\\VID_057E&PID_2000\\*' } "
          "| ForEach-Object { $_.InstanceId }")
    try:
        out = subprocess.run(["powershell.exe", "-NoProfile", "-Command", ps], capture_output=True, text=True,
                             timeout=30).stdout
    except (OSError, subprocess.TimeoutExpired):
        return None
    return [l.strip().rsplit("\\", 1)[-1] for l in out.splitlines() if l.strip()]


def exchange(host, port, send, want, connect=4.0, reply=10.0):
    """(state, text): 'ok' with the reply's first line, 'silent' when it connects and does not answer,
    'refused' when nothing listens, 'unreachable' when the connect gets no reply."""
    s = socket.socket()
    s.settimeout(connect)
    try:
        s.connect((host, port))
    except ConnectionRefusedError:
        s.close()
        return "refused", ""
    except OSError as e:
        s.close()
        return "unreachable", type(e).__name__
    try:
        s.settimeout(reply)
        if send:
            s.sendall(send)
        buf = b""
        while b"\n" not in buf and len(buf) < 4096:
            d = s.recv(4096)
            if not d:
                break
            buf += d
        line = buf.split(b"\n")[0].decode(errors="replace").strip()
        return ("ok" if want in line else "silent"), line
    except OSError as e:
        return "silent", type(e).__name__
    finally:
        s.close()


def probe(host, port):
    if port == 6000:
        return exchange(host, port, b"getVersion\r\n", ".")   # "2.5"; no debugger attach, unlike getTitleID
    if port == 5000:
        return exchange(host, port, b"", "220")
    if port == 5555:
        return exchange(host, port, b"INFO\nBYE\n", "firmware")
    if port == 5556:
        return exchange(host, port, b"PING\n", "OK nxrescue")
    return exchange(host, port, b"", "")


WORDS = {"ok": "answers", "silent": "connects but does not answer (busy with a long command, or stuck)",
         "refused": "refused: nothing listens there", "unreachable": "no reply to the connect"}


def health(host):
    ms = ping(host)
    print(f"{time.strftime('%H:%M:%S')} {host}")
    print(f"  ping          {'answers in %.0f ms' % ms if ms is not None else 'no answer'}")
    got = {}
    for port, name in PORTS.items():
        t0 = time.time()
        state, line = probe(host, port)
        got[port] = state
        extra = f": {line}" if line and state in ("ok", "silent") else (f" ({line})" if line else "")
        print(f"  {name:<12} {port}  {WORDS[state]}{extra}  [{time.time() - t0:.2f} s]")
    serials = usb_serials()
    stock = bool(serials) and BLANKED not in serials
    if serials is not None:
        if not serials:
            print("  USB           no Nintendo Switch device (no cable, or the console is off or asleep)")
        elif stock:
            print(f"  USB           serial {', '.join(serials)}: the console's own, so it runs the STOCK firmware "
                  "(or its sysMMC), not Atmosphere's emuMMC")
        else:
            print(f"  USB           serial {BLANKED}: Atmosphere with the blanked PRODINFO (the emuMMC)")
    up = got[6000] == "ok" and got[5000] == "ok"
    if up:
        print("remote access is up" + ("" if got[5555] == "ok" else
              "; nxdev is not running (recover.py brings it up: HOME, hbmenu by title takeover, nxlink)"))
    elif stock:
        print("the console is in the stock firmware: none of the services exist there. It needs the owner: "
              "POWER held 3 s > Power Options > Turn Off, POWER again, A three times on the lock screen")
    elif got[5556] == "ok":
        dead = [PORTS[p] for p in (6000, 5000) if got[p] != "ok"]
        print(f"{' and '.join(dead)} not answering, nxrescue is: first wait (sys-botbase is one thread and can be "
              f"busy for a minute or two), then `nxhealth.py rescue restart {dead[0]}` (sys-botbase listens "
              "again 21 s later; that its button presses work after a restart is not proven)")
    elif ms is not None:
        print("the console answers pings and nothing else: asleep behind its lock screen, or its sysmodules "
              "lost their listeners; it needs a button on the console. Do not restart it from software")
    else:
        print("the console answers nothing: off, asleep, off the network, or in the stock firmware; it needs "
              "the owner. Do not restart it from software when it is back")
    return 0 if up else 1


def wait(host, ports, timeout):
    t0 = time.time()
    left = list(ports)
    while left and time.time() - t0 < timeout:
        left = [p for p in left if probe(host, p)[0] != "ok"]
        if left:
            time.sleep(3.0)
    took = time.time() - t0
    if left:
        print(f"after {took:.0f} s still not answering: {', '.join(str(p) for p in left)}")
        return 1
    print(f"{', '.join(str(p) for p in ports)} answer after {took:.0f} s")
    return 0


def rescue(host, words):
    word = words[0].upper()
    if word not in ("PING", "STATUS", "RESTART"):
        print("nxrescue takes: ping | status | restart sys-botbase|sys-ftpd")
        return 2
    s = socket.create_connection((host, 5556), timeout=10)
    s.settimeout(40)
    s.sendall(" ".join([word] + words[1:]).encode() + b"\n")
    f = s.makefile("rb")
    rc = 0
    while True:
        l = f.readline()
        if not l:
            break
        text = l.decode(errors="replace").rstrip("\r\n")
        if text == "END":
            break
        print(text)
        if text.startswith("ERR"):
            rc = 1
        if word == "PING":
            break
    s.close()
    return rc


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default=HOST)
    sub = ap.add_subparsers(dest="op")
    p = sub.add_parser("wait")
    p.add_argument("ports", help="comma-separated, e.g. 6000,5000")
    p.add_argument("-t", "--timeout", type=float, default=600)
    p = sub.add_parser("rescue")
    p.add_argument("words", nargs="+", help="ping | status | restart sys-botbase|sys-ftpd")
    a = ap.parse_args()
    if a.op == "wait":
        return wait(a.host, [int(x) for x in a.ports.split(",")], a.timeout)
    if a.op == "rescue":
        try:
            return rescue(a.host, a.words)
        except OSError as e:
            print(f"nxrescue does not answer on {a.host}:5556 ({type(e).__name__}); it is started from nxdev: "
                  "nxdev.py sys start 4200000041574E58")
            return 1
    return health(a.host)


if __name__ == "__main__":
    sys.exit(main())
