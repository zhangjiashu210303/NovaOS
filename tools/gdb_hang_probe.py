#!/usr/bin/env python3
"""Boot NovaOS, run a NVP, wait until it hangs, then attach gdb and dump RIP/stack.

Finds where a program is stuck (e.g. inside ctx.run_ui) by reading the live CPU
registers through QEMU's gdb stub.  The RIP is mapped back to the runner ELF
via the NVP load base printed in the serial log.
"""
import os, sys, time, subprocess, socket, struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QEMU = "qemu-system-x86_64"
CODE = "/usr/share/OVMF/OVMF_CODE_4M.fd"
VARS = "/usr/share/OVMF/OVMF_VARS_4M.fd"
MON = ("127.0.0.1", 45454)
GDB_PORT = 1234

def mon_send(line):
    s = socket.create_connection(MON, timeout=3)
    s.sendall((line + "\n").encode())
    time.sleep(0.15)
    s.close()

def type_text(text):
    out = []
    for ch in text:
        if ch == " ": out.append("spc")
        elif ch == ".": out.append("dot")
        elif ch == "-": out.append("minus")
        elif ch.isupper(): out += ["shift-" + ch.lower()]
        else: out.append(ch)
    return out

def gdb_batch(commands):
    script = "\n".join(commands) + "\n"
    p = subprocess.run(["gdb", "-q", "-batch", "-ex", "set architecture i386:x86-64"]
                       + sum([["-ex", c] for c in commands], []),
                       capture_output=True, text=True, timeout=30)
    return p.stdout + p.stderr

def main():
    cmd_arg = sys.argv[1] if len(sys.argv) > 1 else "run WCRAFTV5.NVP"
    marker = sys.argv[2] if len(sys.argv) > 2 else "WordApp constructed"
    os.chdir(ROOT)
    serial = "build/nvp_gdb_serial.log"
    varscopy = "build/nvp-gdb-vars.fd"
    subprocess.run(["cp", "-f", VARS, varscopy])
    if os.path.exists(serial): os.remove(serial)

    cmd = [QEMU, "-machine", "pc", "-m", "2048M", "-smp", "1", "-display", "none",
           "-no-reboot", "-nographic", "-gdb", "tcp::%d" % GDB_PORT,
           "-drive", "if=pflash,format=raw,unit=0,readonly=on,file=" + CODE,
           "-drive", "if=pflash,format=raw,unit=1,file=" + varscopy,
           "-drive", "file=fat:rw:esp,format=raw,if=ide,index=0",
           "-serial", "file:" + serial,
           "-monitor", "tcp:%s:%d,server,nowait" % MON]
    cmd += ["-vga", "none", "-device", "virtio-gpu-pci,xres=1280,yres=800"]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    base = None
    try:
        t0 = time.time()
        while time.time() - t0 < 60:
            if os.path.exists(serial):
                txt = open(serial, errors="replace").read()
                if "GUI shell started" in txt: break
            time.sleep(0.4)
        time.sleep(1.5)
        for c in type_text(cmd_arg): mon_send("sendkey " + c)
        mon_send("sendkey ret")
        # wait for marker, then a bit more so it is definitely hung
        t1 = time.time()
        while time.time() - t1 < 90:
            txt = open(serial, errors="replace").read()
            if marker in txt: break
            time.sleep(0.5)
        # parse base
        import re
        m = re.search(r"base=(0x[0-9a-fA-F]+)", txt)
        if m: base = int(m.group(1), 16)
        print("[gdb] marker reached=%s base=%s" % (marker in txt, hex(base) if base else None))
        time.sleep(8)  # let it settle into the hang
        out = gdb_batch([
            "target remote :%d" % GDB_PORT,
            "info registers rip rsp rbp rax rcx rdx rsi rdi",
            "x/16gx $rsp",
        ])
        print(out)
        if base:
            m2 = re.search(r"rip\s+0x([0-9a-fA-F]+)", out)
            if m2:
                rip = int(m2.group(1), 16)
                print("[gdb] RIP link-addr = 0x%x" % (rip - base))
    finally:
        subprocess.run(["pkill", "-f", "qemu-system-x86_64"], capture_output=True)

if __name__ == "__main__":
    main()
