#!/usr/bin/env python3
"""Generate C++ data for the two pinned installer fonts."""

import argparse
from pathlib import Path


def write_font(stream, name, path):
    stream.write(f"inline constexpr unsigned char {name}[] = {{\n")
    data = path.read_bytes()
    for start in range(0, len(data), 16):
        values = ", ".join(f"0x{byte:02x}" for byte in data[start:start + 16])
        stream.write(f"    {values},\n")
    stream.write("};\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("regular", type=Path)
    parser.add_argument("bold", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    with args.output.open("w", encoding="utf-8") as stream:
        stream.write("#pragma once\n\nnamespace nhoe::font_data {\n\n")
        write_font(stream, "regular", args.regular)
        write_font(stream, "bold", args.bold)
        stream.write("\n} // namespace nhoe::font_data\n")


if __name__ == "__main__":
    main()
