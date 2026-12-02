#!/usr/bin/env python3
"""PC-side client for the nxdev helper NRO (switch/dev/nxdev). Talks TCP to the Switch."""
import argparse
import os
import socket
import sys
import time

DEFAULT_HOST = os.environ.get("NX_HOST", "192.168.1.242")
PORT = 5555


class NxDev:
    def __init__(self, host=DEFAULT_HOST, timeout=30):
        self.s = socket.create_connection((host, PORT), timeout=timeout)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4 << 20)
        self.f = self.s.makefile("rb")

    def line(self):
        l = self.f.readline()
        if not l:
            raise ConnectionError("connection closed")
        return l.decode(errors="replace").rstrip("\r\n")

    def cmd(self, c):
        self.s.sendall((c + "\n").encode())

    def until_end(self, c):
        self.cmd(c)
        out = []
        while True:
            l = self.line()
            if l == "END":
                return out
            out.append(l)

    def simple(self, c):
        self.cmd(c)
        return self.line()

    def put(self, local, remote, quiet=False, offset=0):
        size = os.path.getsize(local)
        if offset:
            self.cmd(f"APPEND {offset} {size - offset} {remote}")
        else:
            self.cmd(f"PUT {size} {remote}")
        r = self.line()
        if r != "READY":
            raise RuntimeError(f"PUT {remote}: {r}")
        t0 = time.time()
        sent = 0
        last = t0
        with open(local, "rb") as fh:
            fh.seek(offset)
            while True:
                b = fh.read(1 << 20)
                if not b:
                    break
                self.s.sendall(b)
                sent += len(b)
                now = time.time()
                if not quiet and now - last > 2:
                    last = now
                    print(f"  {remote}: {(offset + sent) >> 20}/{size >> 20} MB {sent / max(now - t0, 1e-6) / 1e6:.1f} MB/s", flush=True)
        r = self.line()
        if not r.startswith("OK"):
            raise RuntimeError(f"PUT {remote}: {r}")
        dt = max(time.time() - t0, 1e-6)
        if not quiet:
            print(f"put {local} -> {remote} ({size} bytes, {size / dt / 1e6:.1f} MB/s)")

    def get(self, remote, local):
        self.cmd(f"GET {remote}")
        r = self.line()
        if not r.startswith("SIZE "):
            raise RuntimeError(f"GET {remote}: {r}")
        size = int(r.split()[1])
        left = size
        with open(local, "wb") as fh:
            while left:
                b = self.f.read(min(left, 1 << 20))
                if not b:
                    raise ConnectionError("short read")
                fh.write(b)
                left -= len(b)
        return size

    def close(self):
        try:
            self.cmd("BYE")
            self.line()
        except Exception:
            pass
        self.s.close()


def put_tree(nx, local_root, remote_root):
    for dirpath, _, files in os.walk(local_root):
        rel = os.path.relpath(dirpath, local_root).replace("\\", "/")
        for fn in files:
            rpath = remote_root.rstrip("/") + ("" if rel == "." else "/" + rel) + "/" + fn
            nx.put(os.path.join(dirpath, fn), rpath)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=DEFAULT_HOST)
    sub = ap.add_subparsers(dest="op", required=True)
    sub.add_parser("info")
    sub.add_parser("nosleep")
    p = sub.add_parser("sleep", help="the auto-sleep plans, or set them: sleep <handheld 0-5> <console 0-5> (5 = never)")
    p.add_argument("plans", nargs="*", type=int)
    sub.add_parser("ps", help="which of the system's network programs and the SD card's sysmodules run")
    p = sub.add_parser("sys", help="status, start, stop or restart a sysmodule of the SD card")
    p.add_argument("action", choices=["status", "start", "stop", "restart"]); p.add_argument("program_id")
    sub.add_parser("limits", help="memory, threads and so on the system's processes, the application and the applets use and may use")
    p = sub.add_parser("events", help="the newest entries of the console's play log (boot, sleep, wake, applets)")
    p.add_argument("count", nargs="?", type=int, default=60)
    p = sub.add_parser("ls"); p.add_argument("path", nargs="?", default="sdmc:/")
    p = sub.add_parser("put"); p.add_argument("local"); p.add_argument("remote")
    p = sub.add_parser("puttree"); p.add_argument("local"); p.add_argument("remote")
    p = sub.add_parser("get"); p.add_argument("remote"); p.add_argument("local")
    p = sub.add_parser("cat"); p.add_argument("remote")
    p = sub.add_parser("rm"); p.add_argument("path")
    p = sub.add_parser("mkdir"); p.add_argument("path")
    p = sub.add_parser("mv"); p.add_argument("src"); p.add_argument("dst")
    p = sub.add_parser("launch"); p.add_argument("nro"); p.add_argument("args", nargs="*")
    p = sub.add_parser("reboot", help="refused without --force: after a restart from software a console may boot "
                                      "its stock firmware (a modchipped OLED did), out of the PC's reach")
    p.add_argument("--force", action="store_true")
    sub.add_parser("quit")
    a = ap.parse_args()

    nx = NxDev(a.host)
    try:
        if a.op == "info":
            print("\n".join(nx.until_end("INFO")))
        elif a.op == "nosleep":
            print("\n".join(nx.until_end("NOSLEEP")))
        elif a.op == "sleep":
            if len(a.plans) not in (0, 2):
                ap.error("sleep takes no plans, or the handheld and the console plan")
            print("\n".join(nx.until_end(" ".join(["SLEEP"] + [str(x) for x in a.plans]))))
        elif a.op == "ps":
            print("\n".join(nx.until_end("PS")))
        elif a.op == "sys":
            print("\n".join(nx.until_end(f"SYS {a.action} {a.program_id}")))
        elif a.op == "limits":
            print("\n".join(nx.until_end("LIMITS")))
        elif a.op == "events":
            print("\n".join(nx.until_end(f"EVENTS {a.count}")))
        elif a.op == "ls":
            print("\n".join(nx.until_end(f"LIST {a.path}")))
        elif a.op == "put":
            nx.put(a.local, a.remote)
        elif a.op == "puttree":
            put_tree(nx, a.local, a.remote)
        elif a.op == "get":
            print(nx.get(a.remote, a.local), "bytes")
        elif a.op == "cat":
            tmp = "/tmp/nxdev_cat.tmp"
            nx.get(a.remote, tmp)
            sys.stdout.write(open(tmp, encoding="utf-8", errors="replace").read())
        elif a.op == "rm":
            print(nx.simple(f"DEL {a.path}"))
        elif a.op == "mkdir":
            print(nx.simple(f"MKDIR {a.path}"))
        elif a.op == "mv":
            print(nx.simple(f"MOVE {a.src} {a.dst}"))
        elif a.op == "launch":
            print(nx.simple("LAUNCH " + " ".join([a.nro] + a.args)))
            return
        elif a.op == "reboot":
            print(nx.simple("REBOOT FORCE" if a.force else "REBOOT"))
            return
        elif a.op == "quit":
            print(nx.simple("QUIT"))
            return
    finally:
        nx.close()


if __name__ == "__main__":
    main()
