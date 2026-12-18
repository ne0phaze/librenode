#!/usr/bin/env python3
"""
Build a single self-contained SDR-AllStar HTML web dashboard.
Zero external runtime dependencies: React, CSS, and transpiled JSX are inlined
so the UI works completely offline directly from the SDR board.

Usage:
  python3 web/bundle.py web/index.html
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

def find_esbuild():
    env_bin = os.environ.get("ESBUILD")
    if env_bin and os.path.exists(env_bin):
        return env_bin
    local = os.path.join(HERE, "node_modules", ".bin", "esbuild")
    if os.path.exists(local):
        return local
    path_bin = shutil.which("esbuild")
    if path_bin:
        return path_bin
    subprocess.run(["npm", "ci"], cwd=HERE, check=True, stdout=sys.stderr)
    return local

ESBUILD = find_esbuild()

def transpile_jsx(src, name):
    print(f"[bundle] esbuild {name}...", file=sys.stderr)
    res = subprocess.run(
        [ESBUILD, "--loader=jsx", "--target=es2020", "--minify"],
        cwd=HERE,
        input=src,
        capture_output=True,
        text=True,
    )
    if res.returncode != 0:
        sys.stderr.write(res.stderr)
        res.check_returncode()
    return res.stdout

def read_text(rel):
    with open(os.path.join(HERE, rel), "r", encoding="utf-8") as f:
        return f.read()

out = [
    "<!DOCTYPE html>\n<html>\n<head>\n",
    '<meta charset="utf-8">\n',
    '<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">\n',
    "<title>SDR-AllStar</title>\n",
    '<link rel="icon" href="data:,">\n',
    "<style>\n",
    read_text("styles.css"),
    "</style>\n",
]

for vendor in ("vendor/react.js", "vendor/react-dom.js"):
    out.append("<script>\n")
    out.append(read_text(vendor))
    out.append("\n</script>\n")

out.append('</head>\n<body>\n<div id="root"></div>\n')

for jsx in ("icons.jsx", "ui.jsx", "security.jsx", "allstar.jsx", "app.jsx"):
    js = transpile_jsx(read_text(jsx), jsx)
    out.append(f"<script>\n{js}</script>\n")

out.append("</body>\n</html>\n")
html = "".join(out)

if len(sys.argv) > 1:
    dest = sys.argv[1]
    os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
    with open(dest, "w", encoding="utf-8") as f:
        f.write(html)
    print(f"[bundle] {dest} ({len(html) // 1024} KB)", file=sys.stderr)
else:
    sys.stdout.write(html)
