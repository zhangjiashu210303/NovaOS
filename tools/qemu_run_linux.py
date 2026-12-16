#!/usr/bin/env python3
"""Boot NovaOS in QEMU on Linux with OVMF, drive it via the TCP monitor.

Usage:
  python3 tools/qemu_run_linux.py --keys "ARGUSUI.EXE" --shot build/argus_qemu.ppm
  python3 tools/qemu_run_linux.py --gpu virtio --keys "ARGUSUI.EXE" --shot build/argus_qemu.ppm
"""
import argparse
import os
import shutil
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QEMU = "qemu-system-x86_64"
FW = "/usr/share/OVMF/OVMF_CODE_4M.fd"
VARS_SRC = "/usr/share/OVMF/OVMF_VARS_4M.fd"
MON = ("127.0.0.1", 4444)

KEYS = {
    ' ': 'spc', '.': 'dot', ',': 'comma', '-': 'minus', '/': 'slash',
    '_': 'shift-minus', '\n': 'ret', ';': 'semicolon', '=': 'equal',
}


def monitor(cmds):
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


def type_text(text, delay=0.08):
    cmds = []
    for ch in text:
        if ch in KEYS:
            cmds.append('sendkey ' + KEYS[ch])
        elif ch.isupper():
            cmds.append('sendkey shift-' + ch.lower())
        else:
            cmds.append('sendkey ' + ch)
    if cmds:
        monitor(cmds)
    time.sleep(delay * len(cmds) + 0.4)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gpu', default='std', choices=['std', 'virtio'])
    ap.add_argument('--w', type=int, default=1920)
    ap.add_argument('--h', type=int, default=1080)
    ap.add_argument('--keys', default='')
    ap.add_argument('--mouse', default='',
                    help='comma separated x,y positions to move/click the pointer')
    ap.add_argument('--cmd', default='',
                    help='raw monitor commands separated by semicolons')
    ap.add_argument('--shot', default='build/shot.ppm')
    ap.add_argument('--boot-timeout', type=float, default=90.0)
    ap.add_argument('--mem', default='4096M')
    ap.add_argument('--bios', action='store_true', help='use -bios FW instead of pflash pair')
    ap.add_argument('--after', type=float, default=3.0)
    ap.add_argument('--hold', type=float, default=3.0)
    ap.add_argument('--disk', default='', help='custom IDE data disk (default: disk/ntfs.img)')
    args = ap.parse_args()

    os.chdir(ROOT)
    os.makedirs(os.path.join(ROOT, 'build'), exist_ok=True)
    # Fresh NVRAM every run (stale boot entries make OVMF hang).
    vars_fd = os.path.join(ROOT, 'build', 'edk2-vars.fd')
    shutil.copy(VARS_SRC, vars_fd)

    serial = os.path.join(ROOT, 'build', 'serial.log')
    if os.path.exists(serial):
        os.remove(serial)

    cmd = [QEMU, '-machine', 'pc', '-m', args.mem, '-smp', '1', '-display', 'none']
    if args.gpu == 'virtio':
        cmd += ['-vga', 'none', '-device',
                'virtio-gpu-pci,xres=%d,yres=%d' % (args.w, args.h)]
    else:
        cmd += ['-vga', 'std']
    if getattr(args, 'bios', False):
        # Combined OVMF.fd (code+vars) can be loaded directly with -bios.
        cmd += ['-bios', '/usr/share/ovmf/OVMF.fd']
    else:
        cmd += [
            '-drive', 'if=pflash,format=raw,unit=0,readonly=on,file=' + FW,
            '-drive', 'if=pflash,format=raw,unit=1,file=' + vars_fd,
        ]
    cmd += [
        '-drive', 'file=fat:rw:esp,format=raw,if=ide,index=0',
        '-audiodev', 'none,id=snd0', '-device', 'AC97,audiodev=snd0',
        '-device', 'qemu-xhci',
        '-serial', 'file:' + serial,
        '-monitor', 'tcp:127.0.0.1:4444,server,nowait',
    ]
    # Attach the data disk: --disk override, else the default NTFS image.
    data_disk = args.disk or os.path.join(ROOT, 'disk', 'ntfs.img')
    if args.disk and not os.path.isabs(data_disk):
        data_disk = os.path.join(ROOT, data_disk)
    pre = os.path.join(ROOT, 'disk', 'ntfs.img.pre-exe')
    ntfs = os.path.join(ROOT, 'disk', 'ntfs.img')
    if not args.disk and not os.path.exists(ntfs) and os.path.exists(pre):
        shutil.copy(pre, ntfs)
    if os.path.exists(data_disk):
        cmd += ['-drive', 'file=' + data_disk + ',format=raw,if=ide,index=2']

    print('CMD:', ' '.join(cmd))
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        t0 = time.time()
        booted = False
        while time.time() - t0 < args.boot_timeout:
            if os.path.exists(serial):
                try:
                    data = open(serial, 'r', errors='replace').read()
                except Exception:
                    data = ''
                if 'GUI shell started' in data:
                    booted = True
                    break
            time.sleep(0.5)
        print('booted=%s in %.1fs' % (booted, time.time() - t0))

        time.sleep(args.hold)
        if args.cmd:
            monitor([c for c in args.cmd.split(';') if c])
            time.sleep(1.0)
        if args.mouse:
            pts = [p.split(',') for p in args.mouse.split(';') if p]
            cur = [0, 0]
            cmds = []
            for x, y in pts:
                x, y = int(x), int(y)
                cmds.append('mouse_move %d %d' % (x - cur[0], y - cur[1]))
                cur = [x, y]
            cmds += ['mouse_button 1', 'mouse_button 0']
            monitor(cmds)
            time.sleep(1.0)
        if args.keys:
            for part in args.keys.split(';'):
                type_text(part)
                monitor(['sendkey ret'])
                time.sleep(1.0)
            time.sleep(args.after)

        shot = args.shot.replace('\\', '/')
        monitor(['screendump ' + shot])
        time.sleep(0.5)
        print('shot ->', shot)
    finally:
        try:
            proc.terminate()
        except Exception:
            pass
        time.sleep(0.8)
        try:
            proc.kill()
        except Exception:
            pass

    if os.path.exists(serial):
        txt = open(serial, 'r', errors='replace').read()
        print('----- serial (tail) -----')
        print('\n'.join(txt.splitlines()[-40:]))


if __name__ == '__main__':
    sys.exit(main())
