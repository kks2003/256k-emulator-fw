#!/usr/bin/env python3
import sys
import os

def bin2c(bin_path, out_header_path, var_name):
    with open(bin_path, "rb") as f:
        data = f.read()

    guard = var_name.upper() + "_H"
    lines = []
    lines.append(f"#ifndef {guard}")
    lines.append(f"#define {guard}")
    lines.append("")
    lines.append("#include <stdint.h>")
    lines.append("#include <stddef.h>")
    lines.append("#include \"pico.h\" // __in_flash")
    lines.append("")
    lines.append(f"#define {var_name.upper()}_SIZE {len(data)}")
    lines.append("")
    lines.append(f"static const uint8_t __in_flash(\"{var_name}\") {var_name}[{len(data)}] = {{")

    for i in range(0, len(data), 16):
        chunk = data[i:i+16]
        hex_bytes = ", ".join(f"0x{b:02X}" for b in chunk)
        lines.append(f"    {hex_bytes},")

    lines.append("};")
    lines.append("")
    lines.append(f"#endif // {guard}")
    lines.append("")

    with open(out_header_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print(f"Generated {out_header_path} ({len(data)} bytes, var: {var_name})")

if __name__ == "__main__":
    if len(sys.argv) < 4:
        print("Usage: bin2c.py <input.bin> <output.h> <var_name>")
        sys.exit(1)
    bin2c(sys.argv[1], sys.argv[2], sys.argv[3])
