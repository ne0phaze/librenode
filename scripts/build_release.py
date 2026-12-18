#!/usr/bin/env python3
"""
Package standalone LibreNode release archives for each supported Zynq-7020 board.

Usage:
  python3 scripts/build_release.py --out dist --version v1.0.0
"""
import argparse
import hashlib
import os
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

BOARDS = {
    "libre":      "firmware/allstar_fm_libre.bin",
    "plutoskyr2": "firmware/allstar_fm_plutoskyr2.bin",
}

def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()

def build_board(board, bitstream_rel, out_dir, version):
    bs_path = os.path.join(ROOT, bitstream_rel)
    daemon_path = os.path.join(ROOT, "sw", "librenode_daemon_arm")
    html_path = os.path.join(ROOT, "web", "index.html")
    init_path = os.path.join(ROOT, "scripts", "S99librenode")
    inst_path = os.path.join(ROOT, "scripts", "install.sh")
    lic_path  = os.path.join(ROOT, "LICENSE")
    cred_path = os.path.join(ROOT, "CREDITS.md")

    for p in (bs_path, daemon_path, html_path, init_path, inst_path, lic_path, cred_path):
        if not os.path.exists(p):
            raise SystemExit(f"Missing required release asset: {p}")

    os.makedirs(out_dir, exist_ok=True)
    zip_name = f"librenode-{board}-{version}.zip"
    zip_path = os.path.join(out_dir, zip_name)
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.write(bs_path,     "system_top.bin")
        z.write(daemon_path, "librenode_daemon")
        z.write(html_path,   "index.html")
        z.write(init_path,   "S99librenode")
        z.write(inst_path,   "install.sh")
        z.write(lic_path,    "LICENSE")
        z.write(cred_path,   "CREDITS.md")
    print(f"[release] {zip_name} ({os.path.getsize(zip_path) // 1024} KB) sha256={sha256_file(zip_path)[:16]}...")
    return zip_path

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="dist")
    ap.add_argument("--version", default="dev")
    ap.add_argument("--board", choices=["all"] + list(BOARDS.keys()), default="all")
    args = ap.parse_args()

    targets = BOARDS.items() if args.board == "all" else [(args.board, BOARDS[args.board])]
    paths = [build_board(b, bs, args.out, args.version) for b, bs in targets]

    sums_path = os.path.join(args.out, "SHA256SUMS.txt")
    with open(sums_path, "w", encoding="utf-8") as f:
        for p in paths:
            f.write(f"{sha256_file(p)}  {os.path.basename(p)}\n")
    print(f"[release] wrote {sums_path}")

if __name__ == "__main__":
    main()
