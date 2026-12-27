#!/usr/bin/env python3
"""Create an isolated APPDATA + fake Minecraft 26.1 root for PET_REPLAY (M0).

Only synthetic files are produced: settings/pet configs and a tiny fake jar that
contains a transparent 128x128 ascii.png (no Minecraft assets, textures or data).
"""
import argparse
import shutil
import struct
import zipfile
import zlib
from pathlib import Path


def make_png(width: int, height: int) -> bytes:
    raw = b"".join(b"\x00" + b"\x00\x00\x00\x00" * width for _ in range(height))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    # 文本中已显式包含 \r\n，这里关闭 newline 翻译，避免产生 \r\r\n。
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def main() -> None:
    ap = argparse.ArgumentParser(description="Create M0 replay fixture")
    ap.add_argument("out", type=Path, help="fixture output directory")
    ap.add_argument("--force", action="store_true", help="delete existing output dir first")
    args = ap.parse_args()

    out = args.out.resolve()
    if out.exists():
        if not args.force:
            raise SystemExit(f"fixture already exists: {out} (use --force)")
        shutil.rmtree(out)

    appdata = out / "appdata"
    wincraft = appdata / "WinCraft"
    mc_root = out / "mc"
    jar = mc_root / "versions" / "26.1" / "26.1.jar"
    jar.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(jar, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("assets/minecraft/textures/font/ascii.png", make_png(128, 128))

    write_text(
        wincraft / "settings.ini",
        "[pet]\r\n"
        f"mcPath={mc_root}\r\n"
        "viewWin=0\r\n"
        "viewTex=0\r\n"
        "viewFp=0\r\n"
        "saveSession=0\r\n"
        "overlay=0\r\n"
        "fpsMode=2\r\n",
    )

    def pet_cfg(name: str, active: int) -> str:
        return (
            "[pet]\r\n"
            f"name={name}\r\n"
            f"active={active}\r\n"
            "cape=0\r\n"
            "capeOF=0\r\n"
            "tagScale=1.0\r\n"
            "hitbox=0\r\n"
            "grab=1\r\n"
            "pinTop=0\r\n"
            "rbtnGlobal=0\r\n"
            "[chat]\r\n"
            "thinking=0\r\n"
            "[ai]\r\n"
            "mode=0\r\n"
            "interval=60\r\n"
            "[social]\r\n"
            "enable=1\r\n"
            "approach=1\r\n"
            "need=1\r\n"
            "events=1\r\n"
            "emote=1\r\n"
            "maxDepth=2\r\n"
            "range=16\r\n"
        )

    write_text(wincraft / "pets" / "1" / "config.ini", pet_cfg("Replay1", 1))
    # pet 2 exists but is inactive; script 03 summons it explicitly.
    write_text(wincraft / "pets" / "2" / "config.ini", pet_cfg("Replay2", 0))

    print(f"fixture: {out}")
    print(f"APPDATA={appdata}")
    print(f"mcPath={mc_root}")


if __name__ == "__main__":
    main()
