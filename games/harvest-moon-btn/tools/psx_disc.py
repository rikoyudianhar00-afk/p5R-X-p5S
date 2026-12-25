#!/usr/bin/env python3
"""Small BIN/CUE reader and PS-X EXE extractor for the BTN recompilation prototype.

Only metadata and generated extraction products belong under private/. The disc image
itself must never be committed or uploaded to a public repository.
"""
from __future__ import annotations

import argparse
import json
import re
import struct
from pathlib import Path

SECTOR_RAW = 2352
SECTOR_USER = 2048
MODE2_USER_OFFSET = 24
PSX_EXE_MAGIC = b"PS-X EXE"


def parse_cue(path: Path) -> dict:
    text = path.read_text(encoding="utf-8", errors="replace")
    m = re.search(r'^\s*FILE\s+"([^"]+)"\s+([A-Z0-9]+)', text, re.MULTILINE)
    if not m:
        raise ValueError(f"no FILE entry in {path}")
    tracks = []
    for tm in re.finditer(r'^\s*TRACK\s+(\d+)\s+([^\s]+)', text, re.MULTILINE):
        tracks.append({"number": int(tm.group(1)), "mode": tm.group(2)})
    return {"bin": m.group(1), "file_mode": m.group(2), "tracks": tracks}


def user_data(bin_path: Path, mode: str):
    raw = bin_path.read_bytes()
    if len(raw) % SECTOR_RAW:
        raise ValueError(f"raw image is not a whole 2352-byte sector count: {len(raw)}")
    if mode != "MODE2/2352":
        raise ValueError(f"unsupported track mode {mode}; expected MODE2/2352")
    for sector in range(len(raw) // SECTOR_RAW):
        start = sector * SECTOR_RAW + MODE2_USER_OFFSET
        yield sector, raw[start:start + SECTOR_USER]


def extract_psx_exe(cue_path: Path, out_dir: Path) -> dict:
    cue_path = cue_path.resolve()
    cue = parse_cue(cue_path)
    bin_path = (cue_path.parent / cue["bin"]).resolve()
    if not bin_path.is_file():
        raise FileNotFoundError(bin_path)
    data = b"".join(chunk for _, chunk in user_data(bin_path, cue["tracks"][0]["mode"]))
    offset = data.find(PSX_EXE_MAGIC)
    if offset < 0:
        raise ValueError("PS-X EXE header not found in MODE2 user data")
    if offset + 0x800 > len(data):
        raise ValueError("truncated PS-X EXE header")
    header = data[offset:offset + 0x800]
    u32 = lambda off: struct.unpack_from("<I", header, off)[0]
    meta = {
        "disc": str(bin_path),
        "cue": str(cue_path),
        "raw_bytes": bin_path.stat().st_size,
        "user_bytes": len(data),
        "header_offset_user_data": offset,
        "header_offset_raw": offset // SECTOR_USER * SECTOR_RAW + MODE2_USER_OFFSET + offset % SECTOR_USER,
        "pc0": u32(0x10),
        "gp0": u32(0x14),
        "t_addr": u32(0x18),
        "t_size": u32(0x1C),
        "d_addr": u32(0x20),
        "d_size": u32(0x24),
        "b_addr": u32(0x28),
        "b_size": u32(0x2C),
        "s_addr": u32(0x30),
        "s_size": u32(0x34),
    }
    payload_start = offset + 0x800
    payload_end = payload_start + meta["t_size"] + meta["d_size"]
    if payload_end > len(data):
        raise ValueError("PS-X EXE payload extends beyond disc image")
    payload = data[payload_start:payload_end]
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "SLES_027.81.exe").write_bytes(header + payload)
    (out_dir / "SLES_027.81.text.bin").write_bytes(payload[:meta["t_size"]])
    (out_dir / "SLES_027.81.data.bin").write_bytes(payload[meta["t_size"]:])
    meta.update({"payload_offset_user_data": payload_start, "payload_end_user_data": payload_end})
    (out_dir / "disc.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
    return meta


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("cue", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    meta = extract_psx_exe(args.cue, args.out)
    print(json.dumps(meta, indent=2))


if __name__ == "__main__":
    main()
