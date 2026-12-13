#!/usr/bin/env python3
"""NVP — NovaOS Virtual Program packages.

A single-file application container NovaOS can launch directly:

    header (64 B) | manifest (JSON) | resource table | resource data | PE payload

    offset  size  field
    0       4     magic "NVP1"
    4       2     format version (1)
    6       2     header size (64)
    8       4     flags (bit0: payload is a PE image)
    12      4     payload offset
    16      4     payload length
    20      4     manifest offset
    24      4     manifest length
    28      4     resource table offset (0 = none)
    32      2     resource count
    34      2     entry kind (1 = PE32+ x86-64)
    36      4     payload CRC-32
    40      4     manifest CRC-32
    44      4     total length
    48      4     build time (Unix seconds; 0 when SOURCE_DATE_EPOCH is unset)
    52      12    reserved

    resource entry (44 B): name[32] | offset | length | crc32
      offsets are relative to the start of the resource table, which keeps the
      table valid wherever the kernel maps the package.

Usage:
    nvp.py pack -m manifest.json -p APP.EXE [-r NAME=FILE ...] -o OUT.NVP
    nvp.py info OUT.NVP
    nvp.py verify OUT.NVP
    nvp.py unpack OUT.NVP -d DIR
    nvp.py list DIR
"""

import argparse
import json
import os
import struct
import sys
import zlib

MAGIC = b"NVP1"
HEADER_SIZE = 64
RES_ENTRY = 44


def align(n, a=16):
    return (n + a - 1) & ~(a - 1)


def read_header(data):
    if len(data) < HEADER_SIZE:
        raise SystemExit("nvp: file is smaller than the 64-byte header")
    if data[:4] != MAGIC:
        raise SystemExit("nvp: bad magic %r (expected NVP1)" % data[:4])
    (version, hsize, flags, pay_off, pay_len, man_off, man_len,
     res_off, res_count, kind, pay_crc, man_crc, total, build) = struct.unpack_from(
        "<HHIIIIIIHHIIII", data, 4)
    return dict(version=version, header_size=hsize, flags=flags,
                payload_off=pay_off, payload_len=pay_len,
                manifest_off=man_off, manifest_len=man_len,
                res_off=res_off, res_count=res_count, entry_kind=kind,
                payload_crc=pay_crc, manifest_crc=man_crc,
                total_len=total, build=build)


def parse_resources(data, hdr):
    out = []
    if not hdr["res_off"] or not hdr["res_count"]:
        return out
    base = hdr["res_off"]
    for i in range(hdr["res_count"]):
        off = base + i * RES_ENTRY
        name = data[off:off + 32].split(b"\0")[0].decode("utf-8", "replace")
        roff, rlen, rcrc = struct.unpack_from("<III", data, off + 32)
        out.append(dict(name=name, data=data[base + roff:base + roff + rlen],
                        crc=rcrc, offset=roff, length=rlen))
    return out


def cmd_pack(args):
    manifest_bytes = open(args.manifest, "rb").read()
    try:
        manifest = json.loads(manifest_bytes)
    except json.JSONDecodeError as exc:
        raise SystemExit("nvp: manifest is not valid JSON: %s" % exc)
    for key in ("id", "name", "version"):
        if key not in manifest:
            raise SystemExit("nvp: manifest is missing '%s'" % key)
    manifest_bytes = json.dumps(manifest, ensure_ascii=False,
                                separators=(",", ":")).encode("utf-8")

    payload = open(args.payload, "rb").read()
    if payload[:2] != b"MZ":
        raise SystemExit("nvp: payload %s is not a PE image" % args.payload)

    resources = []
    seen = set()
    for spec in args.resource or []:
        if "=" not in spec:
            raise SystemExit("nvp: resource must be NAME=FILE, got %r" % spec)
        name, path = spec.split("=", 1)
        raw = name.encode("utf-8")
        if len(raw) > 31:
            raise SystemExit("nvp: resource name %r is longer than 31 bytes" % name)
        if name in seen:
            raise SystemExit("nvp: duplicate resource %r" % name)
        seen.add(name)
        blob = open(path, "rb").read()
        resources.append((raw, blob, path))

    man_off = HEADER_SIZE
    res_off = align(man_off + len(manifest_bytes))
    table_len = RES_ENTRY * len(resources)
    data_off = res_off + table_len
    blobs = b""
    entries = b""
    for raw, blob, _path in resources:
        off = data_off - res_off + len(blobs)
        entries += raw.ljust(32, b"\0")
        entries += struct.pack("<III", off, len(blob), zlib.crc32(blob) & 0xFFFFFFFF)
        blobs += blob + b"\0" * (align(len(blob)) - len(blob))
    pay_off = align(data_off + len(blobs)) if resources else align(man_off + len(manifest_bytes))
    total = pay_off + len(payload)
    build = int(os.environ.get("SOURCE_DATE_EPOCH", "0"))

    header = MAGIC + struct.pack(
        "<HHIIIIIIHHIIII", 1, HEADER_SIZE, 1,
        pay_off, len(payload), man_off, len(manifest_bytes),
        res_off if resources else 0, len(resources), 1,
        zlib.crc32(payload) & 0xFFFFFFFF, zlib.crc32(manifest_bytes) & 0xFFFFFFFF,
        total, build) + b"\0" * 12
    assert len(header) == HEADER_SIZE, len(header)

    out = bytearray(header)
    out += manifest_bytes
    out += b"\0" * (res_off - len(out))
    out += entries
    out += blobs
    out += b"\0" * (pay_off - len(out))
    out += payload
    assert len(out) == total

    with open(args.output, "wb") as fh:
        fh.write(out)
    print("packed %s: %s %s, payload %.2f MB, %d resource(s), %.2f MB total" % (
        args.output, manifest["name"], manifest["version"],
        len(payload) / 1048576.0, len(resources), total / 1048576.0))


def load(path):
    data = open(path, "rb").read()
    hdr = read_header(data)
    return data, hdr


def cmd_info(args):
    data, hdr = load(args.package)
    print("package   %s" % args.package)
    print("format    NVP %d (header %d B)" % (hdr["version"], hdr["header_size"]))
    print("size      %d bytes (%.2f MB)" % (len(data), len(data) / 1048576.0))
    print("payload   %d bytes at 0x%X, crc %08X" % (
        hdr["payload_len"], hdr["payload_off"], hdr["payload_crc"]))
    print("manifest  %d bytes at 0x%X, crc %08X" % (
        hdr["manifest_len"], hdr["manifest_off"], hdr["manifest_crc"]))
    print("entry     %s" % ("PE32+ x86-64" if hdr["entry_kind"] == 1 else "unknown"))
    if hdr["build"]:
        import datetime
        print("build     %s" % datetime.datetime.utcfromtimestamp(hdr["build"]))

    man = json.loads(data[hdr["manifest_off"]:hdr["manifest_off"] + hdr["manifest_len"]])
    print("\nmanifest:")
    print(json.dumps(man, indent=2, ensure_ascii=False))

    res = parse_resources(data, hdr)
    if res:
        print("\nresources:")
        for r in res:
            print("  %-20s %8d bytes  crc %08X" % (r["name"], r["length"], r["crc"]))


def cmd_verify(args):
    data, hdr = load(args.package)
    ok = True
    if hdr["total_len"] != len(data):
        print("FAIL total length: header %d, file %d" % (hdr["total_len"], len(data)))
        ok = False
    pay = data[hdr["payload_off"]:hdr["payload_off"] + hdr["payload_len"]]
    if zlib.crc32(pay) & 0xFFFFFFFF != hdr["payload_crc"]:
        print("FAIL payload checksum")
        ok = False
    man = data[hdr["manifest_off"]:hdr["manifest_off"] + hdr["manifest_len"]]
    if zlib.crc32(man) & 0xFFFFFFFF != hdr["manifest_crc"]:
        print("FAIL manifest checksum")
        ok = False
    try:
        json.loads(man)
    except json.JSONDecodeError as exc:
        print("FAIL manifest JSON: %s" % exc)
        ok = False
    for r in parse_resources(data, hdr):
        if zlib.crc32(r["data"]) & 0xFFFFFFFF != r["crc"]:
            print("FAIL resource %s checksum" % r["name"])
            ok = False
    if pay[:2] != b"MZ":
        print("FAIL payload has no MZ header")
        ok = False
    print(("OK   %s — %s %s" % (args.package, json.loads(man)["name"],
                                 json.loads(man)["version"])) if ok
          else "FAIL %s" % args.package)
    return 0 if ok else 1


def cmd_unpack(args):
    data, hdr = load(args.package)
    os.makedirs(args.dir, exist_ok=True)
    man = data[hdr["manifest_off"]:hdr["manifest_off"] + hdr["manifest_len"]]
    open(os.path.join(args.dir, "manifest.json"), "wb").write(man)
    open(os.path.join(args.dir, "payload.exe"), "wb").write(
        data[hdr["payload_off"]:hdr["payload_off"] + hdr["payload_len"]])
    for r in parse_resources(data, hdr):
        open(os.path.join(args.dir, r["name"]), "wb").write(r["data"])
        print("  %s (%d bytes)" % (r["name"], r["length"]))
    print("unpacked to %s" % args.dir)


def cmd_list(args):
    for name in sorted(os.listdir(args.dir)):
        if not name.upper().endswith(".NVP"):
            continue
        try:
            data, hdr = load(os.path.join(args.dir, name))
            man = json.loads(data[hdr["manifest_off"]:hdr["manifest_off"] + hdr["manifest_len"]])
        except Exception as exc:                       # noqa: BLE001
            print("  %-16s <invalid: %s>" % (name, exc))
            continue
        print("  %-16s %-12s %-8s %6.2f MB  %s" % (
            name, man.get("name", "?"), man.get("version", "?"),
            len(data) / 1048576.0, man.get("tagline", "")))


def main(argv=None):
    ap = argparse.ArgumentParser(prog="nvp.py", description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("pack", help="build a package")
    p.add_argument("-m", "--manifest", required=True)
    p.add_argument("-p", "--payload", required=True)
    p.add_argument("-r", "--resource", action="append", default=[])
    p.add_argument("-o", "--output", required=True)
    p.set_defaults(func=cmd_pack)

    for name, fn in (("info", cmd_info), ("verify", cmd_verify)):
        p = sub.add_parser(name)
        p.add_argument("package")
        p.set_defaults(func=fn)

    p = sub.add_parser("unpack")
    p.add_argument("package")
    p.add_argument("-d", "--dir", default="unpacked")
    p.set_defaults(func=cmd_unpack)

    p = sub.add_parser("list")
    p.add_argument("dir", nargs="?", default=".")
    p.set_defaults(func=cmd_list)

    args = ap.parse_args(argv)
    return args.func(args) or 0


if __name__ == "__main__":
    sys.exit(main())
