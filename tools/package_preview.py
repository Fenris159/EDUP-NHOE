#!/usr/bin/env python3
"""Assemble manual-copy ZIPs from explicit build outputs and project resources."""
import argparse
import hashlib
import json
import plistlib
from pathlib import Path, PurePosixPath
import re
import stat
import struct
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[1]
VERSION = "0.21.2"
MAC_COMPANION_VERSION = "0.21.2"
PLATFORMS = ("windows-x64", "linux-proton-x64", "macos-crossover-x64")
GAME_SHA256 = "acfbf3b2e497bb93390756dbb8c8e763982a22b14e790574a0f249bb1cbb18fd"
SDK = ROOT / "third_party/gameinput/4.0.306"
OPENVR = ROOT / "third_party/openvr/0924064316de3effbcd1acf1e309182a2deb1c05"
OPENXR = ROOT / "third_party/openxr/24a1f2b92d212501a2b1b8d30ffd53abf55fcfa8"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def source_commit():
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError(f"Unexpected source commit: {commit}")
    return commit


def source_dirty():
    return bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT, text=True).strip())


def latest_code_commit_timestamp():
    out = subprocess.check_output(
        ["git", "log", "-1", "--format=%ct", "--", "src", "include", "vr", "mac", "third_party",
         "cmake", "config", "installer", "packaging", "CMakeLists.txt"],
        cwd=ROOT, text=True,
    ).strip()
    return int(out) if out else 0


def universal_macho(data):
    if len(data)<48 or data[:4]!=b"\xca\xfe\xba\xbe" or struct.unpack_from(">I",data,4)[0]!=2:
        raise ValueError("Expected universal arm64/x86_64 Mac companion")
    architectures=set()
    for i in range(2):
        cpu,_,offset,size,_=struct.unpack_from(">IIIII",data,8+i*20)
        if offset<48 or size<32 or offset+size>len(data) or data[offset:offset+4]!=b"\xcf\xfa\xed\xfe":
            raise ValueError("Invalid Mac companion slice")
        if struct.unpack_from("<I",data,offset+4)[0]!=cpu or struct.unpack_from("<I",data,offset+12)[0]!=2:
            raise ValueError("Expected executable Mac companion slice")
        architectures.add(cpu)
    if architectures!={0x01000007,0x0100000c}:
        raise ValueError("Expected both arm64 and x86_64 Mac companion slices")


def collect(platform, windows, linux, gamepad, native_mac):
    if platform not in PLATFORMS:
        raise ValueError(f"Unsupported platform: {platform}")
    files = {}

    def add(name, source):
        if name in files:
            raise ValueError(f"Duplicate package path: {name}")
        files[name] = source.read_bytes()

    mac = platform == "macos-crossover-x64"
    if mac:
        add("Copy-to-game/dinput8.dll", gamepad / "crossover-dinput8/dinput8.dll")
        app="ed-macos-haptics.app/Contents/"
        for name in ("Info.plist","MacOS/ed-macos-haptics","_CodeSignature/CodeResources"):
            add("Copy-to-game/"+app+name,native_mac/app/name)
        universal_macho(files["Copy-to-game/"+app+"MacOS/ed-macos-haptics"])
        info=plistlib.loads(files["Copy-to-game/"+app+"Info.plist"])
        if info.get("CFBundleIdentifier")!="org.fenris159.edup-nhoe.haptics" or info.get("CFBundleExecutable")!="ed-macos-haptics":
            raise ValueError("Unexpected native Mac app identity")
        if (info.get("CFBundleVersion") != MAC_COMPANION_VERSION or
                info.get("CFBundleShortVersionString") != MAC_COMPANION_VERSION):
            raise ValueError(f"Expected native Mac companion {MAC_COMPANION_VERSION} with the updated capability checker")
    else:
        add("Copy-to-game/dinput8.dll", windows / "experimental-proxy/dinput8.dll")
        add("Existing-chain/dinput8.dll", windows / "experimental-chain-proxy/dinput8.dll")
    for name, expected in {
        "GameInputRedist.dll": "156030ed7928791df36ab9033061a151be61251054c45cf3ae65cd460509b04e",
        "GameInputRawInputProxy.exe": "d5d34853ccc9d9f8f19644cf71ffba625d0575bbb80ab19fbc2882b632aee174",
    }.items():
        add("Copy-to-game/" + name, SDK / "native/bin/x64" / name)
        if digest(files["Copy-to-game/" + name]) != expected:
            raise ValueError(f"Pinned SDK file changed: {name}")
    # The installer reads this line to decide when an update needs a newer nhoe.ini.
    settings = (ROOT / "config/nhoe.ini").read_bytes()
    if settings.count(b"; Release: development\r\n") != 1:
        raise ValueError("Expected one release line in config/nhoe.ini")
    files["Copy-to-game/nhoe.ini"] = settings.replace(b"; Release: development", f"; Release: {VERSION}".encode())
    helper = "Copy-to-game/ed-vr-haptics/"
    if not mac:
        add(helper + "ed-vr-openxr.dll", windows / "openxr/ed-vr-openxr.dll")
        add(helper + "ed-vr-openxr.json", ROOT / "vr/ed-vr-openxr.json")
    if platform == "windows-x64":
        add(helper + "ed-vr-haptics.exe", windows / "ed-vr-haptics.exe")
        add(helper + "openvr_api.dll", OPENVR / "bin/win64/openvr_api.dll")
        document = "INSTALL-WINDOWS.txt"
    elif platform == "linux-proton-x64":
        add(helper + "ed-vr-haptics", linux / "ed-vr-haptics")
        add(helper + "libed-vr-openxr.so", linux / "libed-vr-openxr.so")
        add(helper + "libopenvr_api.so", OPENVR / "bin/linux64/libopenvr_api.so")
        add(helper + "launch-with-vr.sh", ROOT / "vr/launch-with-vr.sh")
        document = "INSTALL-LINUX.txt"
    else:
        files["Copy-to-game/ed-vr-haptics.ini"] = b"[VR]\r\nEnabled=0\r\n"
        document = "INSTALL-MAC.txt"
    if not mac:
        for source in sorted((ROOT / "vr/resources").iterdir()):
            if source.is_file():
                add(helper + "resources/" + source.name, source)
    notices = {"GameInput.txt": SDK / "LICENSE.txt", "MinHook.txt": ROOT / "third_party/minhook/LICENSE.txt"}
    if not mac:
        notices.update({"OpenVR.txt": OPENVR / "LICENSE", "OpenXR.txt": OPENXR / "LICENSES/MIT.txt"})
    for name, source in notices.items():
        add("notices/" + name, source)
    instructions = (ROOT / "docs" / document).read_text()
    if not mac:
        registration = (ROOT / "docs/OPENXR.txt").read_text()
        intro, remainder = registration.split("\nWINDOWS\n", 1)
        win, remainder = remainder.split("\nLINUX - NATIVE OPENXR LOADER\n", 1)
        native, limits = remainder.split("\nLIMITS\n", 1)
        selected = "WINDOWS\n" + win if platform == "windows-x64" else "LINUX - NATIVE OPENXR LOADER\n" + native
        instructions += "\n" + intro + "\n" + selected + "\nLIMITS\n" + limits
    files["INSTALL.txt"] = instructions.encode()
    for name, data in files.items():
        path = PurePosixPath(name)
        if path.is_absolute() or ".." in path.parts:
            raise ValueError(f"Invalid package path: {name}")
        literal_paths = (str(ROOT.resolve()), str(Path.home().resolve()))
        local_paths = literal_paths + tuple(re.sub(r"[^A-Za-z0-9]", "_", path) for path in literal_paths)
        if any(marker.encode(encoding) in data for marker in local_paths for encoding in ("utf-8", "utf-16le")):
            raise ValueError(f"Local build path embedded in {name}")
        if name.endswith("dinput8.dll"):
            if len(data) < 0x40:
                raise ValueError(f"Expected x64 Windows proxy: {name}")
            offset = struct.unpack_from("<I", data, 0x3c)[0]
            if offset + 6 > len(data) or data[offset:offset + 4] != b"PE\0\0" or struct.unpack_from("<H", data, offset + 4)[0] != 0x8664:
                raise ValueError(f"Expected x64 Windows proxy: {name}")
    manifest = {"schema": 2, "profile": "edup-nhoe", "version": VERSION, "platform": platform,
                "source_commit": source_commit(), "source_dirty": source_dirty(),
                "game_sha256": GAME_SHA256, "physical_vr_output_verified": False,
                "gait_boundary_live_verified": False, "automatic_system_configuration": False,
                "mac_physical_output_verified": False, "mac_native_companion_included": mac, "vr_included": not mac,
                "output_routing": "game-slots" if mac else "xinput-detour",
                "linux_hid_compat_included": not mac,
                "shaker_response": not mac,
                "preserve_existing": ["nhoe.ini", "ed-vr-haptics.ini"],
                "supplied_files_sha256": {name: digest(data) for name, data in sorted(files.items())}}
    files["manifest.json"] = (json.dumps(manifest, indent=2) + "\n").encode()
    return files


def write_package(platform, files, destination):
    destination.mkdir(parents=True, exist_ok=True)
    output = destination / f"EDUP-NHOE-{VERSION}-{platform}.zip"
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for name, data in sorted(files.items()):
            info = zipfile.ZipInfo(name, (2026, 11, 17, 0, 0, 0))
            info.create_system = 3
            executable = name.endswith(("/ed-vr-haptics", "/launch-with-vr.sh", "/MacOS/ed-macos-haptics"))
            info.external_attr = (stat.S_IFREG | (0o755 if executable else 0o644)) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, data)
    with zipfile.ZipFile(output) as archive:
        if archive.testzip() is not None or set(archive.namelist()) != set(files):
            raise ValueError("Archive integrity check failed")
        if any(archive.read(name) != data for name, data in files.items()):
            raise ValueError("Archive member changed")
    checksum = digest(output.read_bytes())
    output.with_suffix(".zip.sha256").write_text(checksum + "  " + output.name + "\n")
    return {"path": str(output), "sha256": checksum, "files": len(files)}


def assemble_all(windows, linux, gamepad, native_mac, destination):
    # Validate every platform before writing any release output.
    contents = {platform: collect(platform, windows, linux, gamepad, native_mac) for platform in PLATFORMS}
    return [write_package(platform, files, destination) for platform, files in contents.items()]


def check_release_inputs(windows, linux, gamepad, native_mac, allow_dirty=False):
    if not allow_dirty and source_dirty():
        raise ValueError("Refusing to package a dirty working tree (commit changes first or pass --allow-dirty)")
    head = source_commit()
    cutoff = latest_code_commit_timestamp()
    shipped_binaries = (
        (windows / "experimental-proxy/dinput8.dll", windows / "experimental-proxy/dinput8.dll.provenance.json"),
        (windows / "experimental-chain-proxy/dinput8.dll", windows / "experimental-chain-proxy/dinput8.dll.provenance.json"),
        (windows / "openxr/ed-vr-openxr.dll", windows / "openxr/ed-vr-openxr.dll.provenance.json"),
        (windows / "ed-vr-haptics.exe", windows / "ed-vr-haptics.exe.provenance.json"),
        (linux / "ed-vr-haptics", linux / "ed-vr-haptics.provenance.json"),
        (linux / "libed-vr-openxr.so", linux / "libed-vr-openxr.so.provenance.json"),
        (gamepad / "crossover-dinput8/dinput8.dll", gamepad / "crossover-dinput8/dinput8.dll.provenance.json"),
        (native_mac / "ed-macos-haptics.app/Contents/MacOS/ed-macos-haptics", native_mac / "ed-macos-haptics.provenance.json"),
    )
    for binary, prov_path in shipped_binaries:
        if not binary.is_file():
            raise FileNotFoundError(f"Missing shipped binary: {binary}")
        if not prov_path.is_file():
            raise ValueError(f"Missing link provenance stamp ({prov_path}); rebuild {binary.name} from {head}")
        prov = json.loads(prov_path.read_text())
        if prov.get("edup_next_dev"):
            raise ValueError(f"Development-only EDUP Next trust enabled for {binary}. Rebuild without EDUP_NEXT_DEVELOPMENT_DLL.")
        if prov.get("source_commit") != head:
            raise ValueError(f"Build provenance commit mismatch for {binary} ({prov.get('source_commit')} != {head})")
        if not allow_dirty and prov.get("source_dirty") is not False:
            raise ValueError(f"Build artifact {binary} was linked from a dirty working tree")
        actual_sha = digest(binary.read_bytes())
        if prov.get("binary_sha256") != actual_sha:
            raise ValueError(f"Build provenance binary hash mismatch for {binary} (relink required)")
        if cutoff and binary.stat().st_mtime < cutoff:
            raise ValueError(f"Stale build artifact predates latest source commit: {binary}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--windows-build", type=Path, required=True)
    parser.add_argument("--linux-build", type=Path, required=True)
    parser.add_argument("--gamepad-build", type=Path, required=True, help="Root Windows build containing the CrossOver proxy")
    parser.add_argument("--mac-build", type=Path, required=True, help="Native macOS build containing the signed universal app")
    parser.add_argument("--output", type=Path, default=ROOT / "dist")
    parser.add_argument("--allow-dirty", action="store_true", help="Permit packaging from a dirty tree for local previews")
    args = parser.parse_args()
    windows, linux, gamepad, native_mac = (
        args.windows_build.resolve(), args.linux_build.resolve(),
        args.gamepad_build.resolve(), args.mac_build.resolve(),
    )
    if not args.allow_dirty:
        check_release_inputs(windows, linux, gamepad, native_mac, allow_dirty=False)
    packages = assemble_all(windows, linux, gamepad, native_mac, args.output.resolve())
    print(json.dumps(packages, indent=2))


if __name__ == "__main__":
    main()
