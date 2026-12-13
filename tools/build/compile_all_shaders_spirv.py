#!/usr/bin/env python3
"""Compiles all SPIR-V shaders for a target."""

import os
import sys
import subprocess
import argparse

# Add the Vulkan SDK bin to PATH if VULKAN_SDK is set
vulkan_sdk = os.environ.get("VULKAN_SDK")
if vulkan_sdk:
    bin_dir = os.path.join(vulkan_sdk, "bin")
    if os.path.isdir(bin_dir):
        os.environ["PATH"] = bin_dir + os.pathsep + os.environ.get("PATH", "")

# Import the compile_shader_spirv module
sys.path.insert(0, os.path.dirname(__file__))
from compile_shader_spirv import main as compile_shader

SPIRV_STAGES = {
    "vs": "vert", "hs": "tesc", "ds": "tese",
    "gs": "geom", "ps": "frag", "cs": "comp",
}

def parse_stage(filename):
    basename = os.path.splitext(filename)[0]
    identifier = basename.replace(".", "_")
    stage_key = identifier[-2:]
    if stage_key not in SPIRV_STAGES:
        return None, None
    return stage_key, SPIRV_STAGES[stage_key]

def main():
    parser = argparse.ArgumentParser(description="Compile all SPIR-V shaders for a target")
    parser.add_argument("shader_dir", help="Directory containing shader sources")
    parser.add_argument("bytecode_dir", help="Output directory for compiled shaders")
    parser.add_argument("vulkan_sdk", help="Path to Vulkan SDK")
    args = parser.parse_args()

    # Set VULKAN_SDK for the compile_shader_spirv module
    os.environ["VULKAN_SDK"] = args.vulkan_sdk

    shader_dir = args.shader_dir
    bytecode_dir = args.bytecode_dir

    os.makedirs(bytecode_dir, exist_ok=True)

    # Find all shader sources
    sources = []
    for ext in (".xesl", ".glsl", ".xesli", ".glsli"):
        for root, dirs, files in os.walk(shader_dir):
            for f in files:
                if f.endswith(ext):
                    sources.append(os.path.join(root, f))

    if not sources:
        print(f"No shader sources found in {shader_dir}")
        return 1

    print(f"Compiling {len(sources)} SPIR-V shaders...")

    failed = 0
    for src in sources:
        src_name = os.path.basename(src)
        stage_key, spirv_stage = parse_stage(src_name)
        if spirv_stage is None:
            print(f"Skipping {src_name}: cannot determine shader stage")
            continue

        identifier = os.path.splitext(src_name)[0].replace(".", "_")
        output_path = os.path.join(bytecode_dir, f"{identifier}.h")

        # Call the original compile_shader_spirv.py logic
        sys.argv = ["compile_shader_spirv.py", src, output_path, args.vulkan_sdk]
        result = compile_shader()
        if result != 0:
            print(f"Failed to compile {src_name}")
            failed += 1
        else:
            print(f"  {src_name} -> {identifier}.h")

    if failed > 0:
        print(f"{failed} shaders failed to compile")
        return 1

    print("All shaders compiled successfully")
    return 0

if __name__ == "__main__":
    sys.exit(main())