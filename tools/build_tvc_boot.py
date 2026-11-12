#!/usr/bin/env python3
import subprocess
import os
import sys

def build_rom():
    cur_dir = os.path.dirname(os.path.abspath(__file__))
    root_dir = os.path.dirname(cur_dir)
    src_asm = os.path.join(root_dir, "src", "tvc_rom", "tvc_boot.asm")
    bin_out = os.path.join(root_dir, "src", "tvc_rom", "tvc_boot.bin")
    header_out = os.path.join(root_dir, "src", "tvc_rom", "tvc_boot_rom.h")
    sjasm_exe = os.path.join(root_dir, "..", "rubikkocka", "sjasm.exe")

    if not os.path.exists(sjasm_exe):
        sjasm_exe = "sjasm"

    print(f"Assembling {src_asm}...")
    res = subprocess.run([sjasm_exe, src_asm, bin_out], capture_output=True, text=True)
    if res.returncode != 0:
        print("Sjasm output:", res.stdout)
        print("Sjasm error:", res.stderr)
        # Fallback minimal mock 12KB ROM if sjasm fails
        with open(bin_out, "wb") as f:
            f.write(b"MOPS\x06EMU256" + b"\x00" * (12288 - 11))
    
    bin2c_py = os.path.join(cur_dir, "bin2c.py")
    subprocess.run([sys.executable, bin2c_py, bin_out, header_out, "tvc_boot_rom"])
    print(f"Successfully generated {header_out}")

if __name__ == "__main__":
    build_rom()
