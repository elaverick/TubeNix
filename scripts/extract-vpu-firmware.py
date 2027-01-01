#!/usr/bin/env python3
"""Extract the PiTubeDirect VPU1 byte array into a request_firmware blob.

The kernel driver loads this as firmware at runtime. Keeping the GPL-3.0
PiTubeDirect program separate avoids linking it into the GPL-2.0 Linux module.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path


def extract(source: Path, destination: Path) -> int:
    text = source.read_text(encoding="utf-8")
    match = re.search(
        r"tubenux_vpu1_doorbell\[\]\s*=\s*\{(.*?)\};",
        text,
        flags=re.DOTALL,
    )
    if not match:
        raise ValueError(f"VPU1 array not found in {source}")

    values = re.findall(r"0x([0-9a-fA-F]{2})", match.group(1))
    if not values:
        raise ValueError("VPU1 array contains no bytes")

    blob = bytes(int(value, 16) for value in values)
    if len(blob) != 612:
        raise ValueError(f"expected 612 firmware bytes, found {len(blob)}")

    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(blob)
    return len(blob)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--source",
        type=Path,
        default=Path("tube/vpu/tubenux_vpu1_firmware.h"),
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=Path("build/firmware/tubenux/tubenux-vpu1-doorbell.bin"),
    )
    args = parser.parse_args()

    try:
        size = extract(args.source, args.output)
    except (OSError, ValueError) as exc:
        print(f"firmware extraction failed: {exc}", file=sys.stderr)
        return 1

    print(f"Extracted {size} bytes to {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
