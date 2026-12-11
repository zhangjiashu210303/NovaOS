#!/usr/bin/env python3
"""Boot NovaOS with a FAT32 disk, a CD-ROM and a floppy attached, run a
shell command (e.g. 'disks' or 'wtest N:\\x'), grab serial + screendump."""
import os, sys, time, socket, argparse, subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QEMU = "qemu-system-x86_64"
CODE = "/usr/share/OVMF/OVMF_CODE_4M.fd"
VARS = "/usr/share/OVMF/OVMF_VARS_4M.fd"
MON = 4466

KEYS = {" ": "spc", ".": "dot", ",": "comma", "-": "minus", "/": "slash",
        "\\": "backslash", ":": "shift-semicolon"}


def mon_send(cmds, pause=0.04):
    with socket.create_connection(("127.0.0.1", MON), timeout=5) as s:
        f = s.makefile("rwb", buffering=0)
        time.sleep(0.2)
        s.settimeout(0.2)
        try: f.read(8192)
        except Exception: pass
        for c in cmds:
            f.write((c + "\n").encode())
            time.sleep(pause)


def type_text(text):
    out = []
    for ch in text:
        if ch in KEYS: out.append("sendkey " + KEYS[ch])
        elif ch.isupper(): out.append("sendkey shift-" + ch.lower())
        else: out.append("sendkey " + ch)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cmd", default="disks")
    ap.add_argument("--cmd2", default="")
    ap.add_argument("--shot", default="build/storage.ppm")
    ap.add_argument("--wait", type=float, default=30)
    ap.add_argument("--settle", type=float, default=8)
    args = ap.parse_args()
    os.chdir(ROOT)
    os.makedirs("build", exist_ok=True)
    serial = "build/storage_serial.log"
    varscopy = "build/storage-vars.fd"
    subprocess.run(["cp", "-f", VARS, varscopy])
    for p in (serial, args.shot):
        if os.path.exists(p): os.remove(p)

    # IDE layout:
    #   index=0 primary master    -> ESP (boot)
    #   index=1 primary slave     -> FAT32 test disk (MBR)
    #   index=2 secondary master  -> CD-ROM (ATAPI)
    #   floppy drive A:           -> FAT12 test floppy
    cmd = [QEMU, "-machine", "pc", "-m", "2048M", "-smp", "1", "-display", "none",
           "-no-reboot", "-nographic",
           "-drive", "if=pflash,format=raw,unit=0,readonly=on,file=" + CODE,
           "-drive", "if=pflash,format=raw,unit=1,file=" + varscopy,
           "-drive", "file=fat:rw:esp,format=raw,if=ide,index=0",
           "-drive", "file=build/testdisk.img,format=raw,if=ide,index=1",
           "-drive", "file=build/testcd.iso,format=raw,if=ide,index=2,media=cdrom",
           "-drive", "file=build/ntfstest.img,format=raw,if=ide,index=3",
           "-drive", "file=build/testfloppy.img,format=raw,if=floppy,index=0",
           "-serial", "file:" + serial,
           "-monitor", "tcp:127.0.0.1:%d,server,nowait" % MON,
           "-vga", "none", "-device", "virtio-gpu-pci,xres=1280,yres=800"]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        t0 = time.time(); started = False
        while time.time() - t0 < args.wait:
            if os.path.exists(serial):
                try: txt = open(serial, errors="replace").read()
                except Exception: txt = ""
                if "GUI shell started" in txt: started = True; break
            time.sleep(0.4)
        print("[boot] shell started=%s after %.1fs" % (started, time.time() - t0))
        time.sleep(1.5)
        print("[input] %s" % args.cmd)
        mon_send(type_text(args.cmd) + ["sendkey ret"])
        time.sleep(1.0)
        if args.cmd2:
            print("[input] %s" % args.cmd2)
            mon_send(type_text(args.cmd2) + ["sendkey ret"])
            time.sleep(1.0)
        time.sleep(args.settle)
        mon_send(["screendump " + args.shot.replace("\\", "/")])
        time.sleep(0.5)
        print("[shot] -> %s" % args.shot)
    finally:
        try: proc.terminate()
        except Exception: pass
        time.sleep(0.5)
        subprocess.run(["pkill", "-9", "-x", "qemu-system-x86_64"], capture_output=True)
        txt = open(serial, errors="replace").read() if os.path.exists(serial) else ""
        print("----- serial tail -----")
        print("\n".join(txt.splitlines()[-60:]))


if __name__ == "__main__":
    main()
