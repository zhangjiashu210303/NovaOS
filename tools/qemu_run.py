#!/usr/bin/env python3
"""Boot NovaOS in QEMU and drive it through the human monitor.

Usage:
  python tools/qemu_run.py --gpu virtio --keys "virtio;gpu" --shot build/x.ppm
  python tools/qemu_run.py --gpu stdvga --shot build/y.ppm

--gpu virtio boots with -vga none + virtio-gpu-pci (primary display),
--gpu stdvga keeps the Bochs VBE path so both drivers can be compared.
"""
import argparse
import os
import re
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QEMU = r"C:\Program Files\qemu\qemu-system-x86_64.exe"
FW = r"C:\Program Files\qemu\share\edk2-x86_64-code.fd"
MON = ("127.0.0.1", 4444)

KEYS = {
    ' ': 'spc', '.': 'dot', ',': 'comma', '-': 'minus', '/': 'slash',
    '_': 'shift-minus', '\n': 'ret', ';': 'semicolon', '=': 'equal',
}


def monitor(cmds):
    """Send a list of monitor commands over the TCP monitor and read back."""
    out = []
    with socket.create_connection(MON, timeout=5) as s:
        f = s.makefile('rwb', buffering=0)
        time.sleep(0.2)
        try:
            s.settimeout(0.3)
            f.read(4096)
        except Exception:
            pass
        for c in cmds:
            f.write((c + '\n').encode())
            time.sleep(0.25)
            try:
                s.settimeout(0.3)
                out.append(f.read(8192).decode('utf-8', 'replace'))
            except Exception:
                pass
        s.settimeout(5)
    return ''.join(out)


def type_text(text, delay=0.09):
    cmds = []
    for ch in text:
        if ch in KEYS:
            cmds.append('sendkey ' + KEYS[ch])
        elif ch.isupper():
            cmds.append('sendkey shift-' + ch.lower())
        else:
            cmds.append('sendkey ' + ch)
    monitor(cmds) if cmds else None
    time.sleep(delay * len(cmds) + 0.5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gpu', default='virtio', choices=['virtio', 'stdvga'])
    ap.add_argument('--w', type=int, default=1920)
    ap.add_argument('--h', type=int, default=1080)
    ap.add_argument('--keys', default='')
    ap.add_argument('--shot', default='build/shot.ppm')
    ap.add_argument('--boot-timeout', type=float, default=40.0)
    ap.add_argument('--after', type=float, default=1.5,
                    help='seconds to wait after typing before screendump')
    ap.add_argument('--hold', type=float, default=2.5,
                    help='seconds to idle after boot before typing')
    ap.add_argument('--mouse', default='',
                    help='comma separated x,y positions to move the pointer to')
    args = ap.parse_args()

    os.chdir(ROOT)
    subprocess.run(['taskkill', '/F', '/IM', 'qemu-system-x86_64.exe'],
                   capture_output=True)
    time.sleep(0.4)
    serial = os.path.join(ROOT, 'build', 'serial.log')
    if os.path.exists(serial):
        os.remove(serial)
    # Start from a pristine NVRAM every run: a stale boot entry left behind by
    # a previous session makes OVMF hang before it reaches the boot volume.
    vars_fd = os.path.join(ROOT, 'build', 'edk2-vars.fd')
    src = r'C:\Program Files\qemu\share\edk2-i386-vars.fd'
    if os.path.exists(src):
        subprocess.run(['cmd', '/c', 'copy', '/y', src, vars_fd],
                       capture_output=True)

    cmd = [QEMU, '-machine', 'pc', '-m', '512M', '-smp', '1', '-display', 'none']
    if args.gpu == 'virtio':
        cmd += ['-vga', 'none', '-device',
                'virtio-gpu-pci,xres=%d,yres=%d' % (args.w, args.h)]
    else:
        cmd += ['-vga', 'std']
    cmd += [
        '-drive', 'if=pflash,format=raw,unit=0,readonly=on,file=' + FW,
        '-drive', 'if=pflash,format=raw,unit=1,file=build\\edk2-vars.fd',
        '-drive', 'file=fat:rw:esp,format=raw,if=ide,index=0',
        '-drive', 'file=disk\\ntfs.img,format=raw,if=ide,index=2',
        '-audiodev', 'none,id=snd0', '-device', 'AC97,audiodev=snd0',
        '-device', 'qemu-xhci',
        '-serial', 'file:build\\serial.log',
        '-monitor', 'tcp:127.0.0.1:4444,server,nowait',
    ]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        t0 = time.time()
        while time.time() - t0 < args.boot_timeout:
            if os.path.exists(serial):
                try:
                    data = open(serial, 'r', errors='replace').read()
                except Exception:
                    data = ''
                if 'GUI shell started' in data:
                    break
            time.sleep(0.4)
        else:
            print('!! shell did not start within %.0fs' % args.boot_timeout)
        print('boot took %.1fs' % (time.time() - t0))

        time.sleep(args.hold)
        if args.mouse:
            pts = [p.split(',') for p in args.mouse.split(';') if p]
            cur = [0, 0]
            cmds = []
            for x, y in pts:
                x, y = int(x), int(y)
                cmds.append('mouse_move %d %d' % (x - cur[0], y - cur[1]))
                cur = [x, y]
            monitor(cmds)
            time.sleep(0.8)
        if args.keys:
            for part in args.keys.split(';'):
                type_text(part)
                monitor(['sendkey ret'])
                time.sleep(0.9)
            time.sleep(args.after)

        shot = args.shot.replace('\\', '/')
        monitor(['screendump ' + shot])
        time.sleep(0.4)
        print('shot ->', shot)
    finally:
        try:
            proc.terminate()
        except Exception:
            pass
        time.sleep(0.5)
        subprocess.run(['taskkill', '/F', '/IM', 'qemu-system-x86_64.exe'],
                       capture_output=True)

    if os.path.exists(serial):
        txt = open(serial, 'r', errors='replace').read()
        print('----- serial (tail) -----')
        print('\n'.join(txt.splitlines()[-30:]))


if __name__ == '__main__':
    sys.exit(main())
