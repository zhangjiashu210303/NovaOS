#!/usr/bin/env python3
"""Boot NovaOS under Linux QEMU, type a shell command via the monitor, capture
serial log + a screendump.  Linux counterpart of the Windows qemu_run.py.

Usage:
  python3 tools/run_nvp_interactive.py --cmd "run NVPCHAIN.NVP" \
      --shot build/nvpchain.ppm --wait 20
"""
import argparse
import os
import socket
import subprocess
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QEMU = "qemu-system-x86_64"
CODE = "/usr/share/OVMF/OVMF_CODE_4M.fd"
VARS = "/usr/share/OVMF/OVMF_VARS_4M.fd"
MON = ("127.0.0.1", 4455)

KEYS = {
    " ": "spc", ".": "dot", ",": "comma", "-": "minus", "/": "slash",
    "_": "shift-minus", "\\": "backslash", ":": "shift-semicolon",
}


def mon_send(cmds, pause=0.05):
    out = []
    with socket.create_connection(MON, timeout=5) as s:
        f = s.makefile("rwb", buffering=0)
        time.sleep(0.2)
        s.settimeout(0.2)
        try:
            f.read(8192)
        except Exception:
            pass
        for c in cmds:
            f.write((c + "\n").encode())
            time.sleep(pause)
            try:
                out.append(f.read(8192).decode("utf-8", "replace"))
            except Exception:
                pass
    return "".join(out)


def type_text(text):
    cmds = []
    for ch in text:
        if ch in KEYS:
            cmds.append("sendkey " + KEYS[ch])
        elif ch.isupper():
            cmds.append("sendkey shift-" + ch.lower())
        elif ch.isdigit():
            cmds.append("sendkey " + ch)
        else:
            cmds.append("sendkey " + ch)
    return cmds


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cmd", default="")
    ap.add_argument("--shot", default="build/nvp.ppm")
    ap.add_argument("--wait", type=float, default=25.0)
    ap.add_argument("--gpu", default="virtio")
    ap.add_argument("--settle", type=float, default=6.0)
    args = ap.parse_args()

    os.chdir(ROOT)
    os.makedirs("build", exist_ok=True)
    serial = "build/nvp_serial.log"
    varscopy = "build/nvp-ovmf-vars.fd"
    subprocess.run(["cp", "-f", VARS, varscopy])
    for p in (serial, args.shot):
        if os.path.exists(p):
            os.remove(p)

    cmd = [
        QEMU, "-machine", "pc", "-m", "2048M", "-smp", "1", "-display", "none",
        "-no-reboot", "-nographic",
        "-drive", "if=pflash,format=raw,unit=0,readonly=on,file=" + CODE,
        "-drive", "if=pflash,format=raw,unit=1,file=" + varscopy,
        "-drive", "file=fat:rw:esp,format=raw,if=ide,index=0",
        "-serial", "file:" + serial,
        "-monitor", "tcp:127.0.0.1:%d,server,nowait" % MON[1],
    ]
    if args.gpu == "virtio":
        cmd += ["-vga", "none", "-device", "virtio-gpu-pci,xres=1280,yres=800"]
    else:
        cmd += ["-vga", "std"]

    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        t0 = time.time()
        started = False
        while time.time() - t0 < args.wait:
            if os.path.exists(serial):
                try:
                    data = open(serial, "r", errors="replace").read()
                except Exception:
                    data = ""
                if "GUI shell started" in data:
                    started = True
                    break
            time.sleep(0.4)
        print("[boot] shell started=%s after %.1fs" % (started, time.time() - t0))
        time.sleep(1.5)

        if args.cmd:
            print("[input] typing: %s" % args.cmd)
            mon_send(type_text(args.cmd))
            time.sleep(0.4)
            mon_send(["sendkey ret"])
            print("[input] entered")

        time.sleep(args.settle)
        mon_send(["screendump " + args.shot.replace("\\", "/")])
        time.sleep(0.5)
        print("[shot] -> %s" % args.shot)
    finally:
        try:
            proc.terminate()
        except Exception:
            pass
        time.sleep(0.5)
        subprocess.run(["pkill", "-f", "qemu-system-x86_64"], capture_output=True)

    if os.path.exists(serial):
        txt = open(serial, "r", errors="replace").read()
        print("----- serial (tail 40) -----")
        print("\n".join(txt.splitlines()[-40:]))
        nvp_lines = [l for l in txt.splitlines()
                     if "NVP" in l or "nvp" in l or "Shell input" in l
                     or "BRIDGE" in l or "bridge" in l or "err" in l.lower()]
        print("----- NVP-related lines -----")
        print("\n".join(nvp_lines[-40:]))


if __name__ == "__main__":
    main()
