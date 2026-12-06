#!/usr/bin/env python3
"""Verify Linux SteamVR companion rejects non-SteamVR OpenVR runtimes before loading vrclient.so."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


def main():
    binary, client_so = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    with TemporaryDirectory(prefix="steamvr-preflight-") as scratch:
        runtime = Path(scratch) / "openvr-runtime"
        bin_dir = runtime / "bin/linux64"
        bin_dir.mkdir(parents=True)
        shutil.copyfile(client_so, bin_dir / "vrclient.so")
        marker = runtime / "runtime-loaded.txt"
        env = {k: v for k, v in os.environ.items() if not k.startswith("VR_")}
        env.update(VR_OVERRIDE=str(runtime), VR_CONFIG_PATH=str(runtime), VR_LOG_PATH=str(runtime))
        command = [str(binary), "--seconds", "1"]

        result = subprocess.run(command, cwd=runtime, env=env, capture_output=True, text=True, timeout=30)
        if result.returncode != 1 or marker.exists() or "OpenVR is not configured for SteamVR" not in result.stderr:
            raise RuntimeError(f"Linux companion failed to reject a non-SteamVR runtime: {result.stderr}")

        (bin_dir / "vrserver").touch()
        result = subprocess.run(command, cwd=runtime, env=env, capture_output=True, text=True, timeout=30)
        if result.returncode != 1 or not marker.is_file() or "Interface Not Found (105)" not in result.stderr:
            raise RuntimeError(f"Linux companion failed to initialize the configured SteamVR runtime: {result.stderr}")
    print("PASS Linux SteamVR runtime preflight")


if __name__ == "__main__":
    main()
