#!/usr/bin/env python3
"""Run synthetic Windows boundary fixtures; no game or controller is used."""
import argparse
import json
import mmap
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import time


def windows(path):
    return str(path) if os.name == "nt" else "Z:" + str(path).replace("/", "\\")


def build_identity(header):
    match = re.search(r'^#define EDUP_BUILD_IDENTITY "([A-Za-z0-9._+/-]+)"$', header.read_text(), re.M)
    if match is None:
        raise RuntimeError(f"Missing build identity in {header}")
    return match[1]


def verify_steamvr_start(prefix, env, vr, owned):
    runtime = owned / "openvr-runtime"
    bin_dir = runtime / "bin"
    server = bin_dir / "win64/vrserver.exe"
    server.parent.mkdir(parents=True)
    client = vr / "verification/vr-runtime/vrclient_x64.dll"
    shutil.copyfile(client, bin_dir / client.name)
    marker = runtime / "runtime-loaded.txt"
    runtime_env = dict(env, VR_OVERRIDE=windows(runtime), VR_CONFIG_PATH=windows(runtime),
                       VR_LOG_PATH=windows(runtime))
    command = prefix + [str(vr / "ed-vr-haptics.exe"), "--seconds", "1"]
    result = subprocess.run(command, cwd=runtime, env=runtime_env, capture_output=True, text=True, timeout=30)
    if result.returncode != 1 or marker.exists() or "OpenVR is not configured for SteamVR" not in result.stderr:
        raise RuntimeError(f"The companion failed to reject a non-SteamVR runtime: {result.stderr}")
    server.touch()
    result = subprocess.run(command, cwd=runtime, env=runtime_env, capture_output=True, text=True, timeout=30)
    if result.returncode != 1 or not marker.is_file() or "Interface Not Found (105)" not in result.stderr:
        raise RuntimeError(f"The companion failed to initialize the configured SteamVR runtime: {result.stderr}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--vr-build", type=Path)
    args = parser.parse_args()
    build = args.build.resolve()
    if not (build / "CMakeCache.txt").is_file():
        parser.error("--build must be a configured Windows build directory")
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("ED_RUMBLE_", "ED_VR_", "STEAM_COMPAT_"))
           and k not in ("WINEPREFIX", "WINEARCH", "WINEDLLOVERRIDES")}
    prefix = [] if os.name == "nt" else ["wine"]
    if prefix:
        env.update(WINEPREFIX=str(build / "owned-test-prefix"), WINEARCH="win64",
                   WINEDEBUG="-all", WINEDLLOVERRIDES="dinput8=n,b;winemenubuilder.exe=d")
    runs = []
    identity = build_identity(build / "generated/edup_build_identity.hpp")
    with tempfile.TemporaryDirectory(prefix="owned-checks-", dir=build) as directory:
        owned = Path(directory)

        def run(name, executable, arguments=(), result=False, status_build=None):
            if not executable.is_file():
                raise FileNotFoundError(f"Build the fixture first: {executable}")
            output = owned / (name + ".txt")
            command = prefix + [str(executable), *map(str, arguments)]
            if result:
                command.append(windows(output))
            process = subprocess.run(command, env=env, text=True, capture_output=True, timeout=90)
            if process.returncode or (result and (not output.is_file() or output.read_text() != "PASS")):
                raise RuntimeError(f"{name} failed ({process.returncode}):\n{process.stdout}\n{process.stderr}")
            if status_build is not None:
                statuses = list(output.with_name(output.name + ".tmp").glob("EDRumbleRestoration/*/restoration-status.json"))
                if len(statuses) != 1 or json.loads(statuses[0].read_text()).get("build") != status_build:
                    raise RuntimeError(f"{name} runtime status did not identify build {status_build}")
                session_name = statuses[0].parent.name
                if not re.fullmatch(r"\d{4}-\d{2}-\d{2}_\d{2}-\d{2}-\d{2}_pid[1-9]\d*(?:_(?:[2-9]|[1-9]\d+))?", session_name):
                    raise RuntimeError(f"{name} created unexpected diagnostic folder name {session_name!r}")
                routing = statuses[0].with_name("controller-routing.log").read_text().splitlines()
                if (len(routing) != 2 or routing[0] != f"EDUP-NHOE controller routing build={status_build}" or
                        " route=inactive reason=runtime-error " not in routing[1] or " runtime_error=1306 " not in routing[1]):
                    raise RuntimeError(f"{name} did not log the rejected runtime startup")
            runs.append({"name": name, "returncode": process.returncode})
            print("PASS", name, flush=True)

        for name in ("natural_gain", "motor_ownership_policy", "comfort_limiter", "bindings_triggers", "seat_and_routing", "vr_haptics", "mac_haptics", "mac_controller_check",
                     "native_motion_metadata", "onfoot_haptics", "event_bridge", "ship_weapon_motion",
                     "ship_motion_playback", "gameinput_compat_policy", "ffb_mapping", "sco_haptics",
                     "runtime_targets", "openxr_output", "turtle_beach"):
            run(name, build / (name + "_verification.exe"))
        bindings_scratch = owned / "bindings-triggers-win"
        bindings_scratch.mkdir()
        run("bindings_triggers_win", build / "bindings_triggers_win_verification.exe",
            [windows(bindings_scratch)], result=True)
        bridge_file = owned / "edup-nhoe-events.bin"
        run("event_bridge_win", build / "event_bridge_win_verification.exe", [windows(bridge_file)], result=True)
        # Verify the exact host file written by the Windows/Wine binary via native OS mmap!
        with bridge_file.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as mm:
            if len(mm) != 64 + 64 * 256:
                raise RuntimeError(f"Unexpected event bridge file size: {len(mm)}")
            magic, ver, hdr_sz, slot_sz, cap, pid, session_id, write_seq, hb_ms, hdr_flags = struct.unpack_from(
                "<IIIIIIQQQI", mm, 0)
            if (magic != 0x56454445 or ver != 1 or hdr_sz != 64 or slot_sz != 64 or cap != 256 or
                    session_id == 0 or write_seq != 2 or hb_ms < 1700000000000 or hdr_flags != 0):
                raise RuntimeError(f"Unexpected native mmap header: magic={magic:#x} ver={ver} seq={write_seq} flags={hdr_flags}")
            s1 = struct.unpack_from("<QQQQQIHHIf fI", mm, 64)
            s2 = struct.unpack_from("<QQQQQIHHIf fI", mm, 128)
            if (s1[0] % 2 != 0 or s1[1] != 1 or s1[4] != 2048 or s1[5] != 1588410310 or s1[7] != 0x0103 or
                    abs(s1[9] - 5.5) > 0.01 or s2[0] % 2 != 0 or s2[1] != 2 or s2[4] != 2048 or
                    s2[5] != 138697363 or s2[7] != 0x0107 or abs(s2[9] - 5.1) > 0.01):
                raise RuntimeError(f"Native mmap slot verification failed: s1={s1} s2={s2}")
        runs.append({"name": "event_bridge_native_mmap", "returncode": 0})
        print("PASS event_bridge_native_mmap", flush=True)
        run("haptics_config", build / "haptics_config_verification.exe",
            [windows(Path(__file__).resolve().parents[1] / "config/nhoe.ini")])
        run("session_retention", build / "session_retention_verification.exe", [windows(owned / "session-retention")])
        run("ship_motion_ordering", build / "ship_motion_ordering_verification.exe")
        trace = owned / "native-impact-recording"
        trace.mkdir()
        run("native_impact_recording", build / "onfoot_event_trace_verification.exe", [windows(trace)], result=True)
        trace_menu = owned / "native-camera-mute-menu-only"
        trace_menu.mkdir()
        run("native_camera_mute_menu_only", build / "onfoot_event_trace_verification.exe",
            [windows(trace_menu), "menu-only"], result=True)
        run("gameinput_adapter", build / "gameinput_adapter_verification.exe", result=True)
        run("gameinput_saved_controller", build / "gameinput_adapter_verification.exe", ["saved"], result=True)
        run("gameinput_saved_invalid", build / "gameinput_adapter_verification.exe", ["saved-invalid"], result=True)
        run("gameinput_saved_linux", build / "gameinput_adapter_verification.exe", ["saved-linux"], result=True)
        run("gameinput_saved_vid_pid", build / "gameinput_adapter_verification.exe", ["saved-vid-pid"], result=True)
        run("gameinput_multi_reconnect", build / "gameinput_adapter_verification.exe", ["multi"], result=True)
        run("gameinput_ffb_primary", build / "gameinput_adapter_verification.exe", ["ffb"], result=True)
        run("gameinput_ffb_mirror", build / "gameinput_adapter_verification.exe", ["ffb-mirror"], result=True)
        run("dinput_ffb_primary", build / "dinput_ffb_verification.exe", result=True)
        run("dinput_ffb_contention", build / "dinput_ffb_verification.exe", ["contention"], result=True)
        run("mac_output_relay", build / "mac_output_verification.exe", result=True)
        if prefix:
            native = owned / "Mac user's $() `literal` 漢字"
            native.mkdir()
            (native / "ed-macos-haptics.app").mkdir()
            opener = native / "owned-opener"
            opener.write_text("#!/usr/bin/python3\nimport json,pathlib,sys\nargs=sys.argv[1:]\npathlib.Path(args[args.index('--status')+1]).write_text(json.dumps(args))\n")
            opener.chmod(0o755)
            run("mac_native_launch",build / "mac_output_verification.exe",["launch",windows(opener),windows(native)],result=True)
            capture=native / "macos-haptics-status.json"
            deadline=time.monotonic()+3
            while not capture.exists() and time.monotonic()<deadline:
                time.sleep(.01)
            arguments=json.loads(capture.read_text())
            if arguments[:4]!=["-g","-n","-a",str(native / "ed-macos-haptics.app")] or arguments[4:6]!=["--args","--port"] or not 0<int(arguments[6])<65536 or arguments[7:]!=["--token","5a"*16,"--status",str(capture)]:
                raise RuntimeError("Native launcher arguments changed or lost literal path characters")
        backend = windows(build / "verification/backend/ed_rumble_real_xinput9_1_0.dll")
        run("minhook_image_fallback", build / "minhook_image_fallback_verification.exe", [backend])
        for mode in ("patch-restore", "remove-retry", "create-retry", "rip-range", "patch-clearance", "near-retry",
                     "thread-context"):
            run("minhook_image_" + mode.replace("-", "_"), build / "minhook_image_fallback_verification.exe",
                [backend, mode])
        for mode in ("verified", "unknown"):
            run("output_" + mode, build / "xinput_output_verification.exe", [backend, mode], result=True)
            run("crossover_output_" + mode, build / "crossover_output_verification.exe", [backend, mode], result=True)
        run("crossover_output_alias", build / "crossover_output_verification.exe", [backend, "alias"], result=True)
        run("output_proxy", build / "xinput_output_verification.exe", [backend, "proxy"], result=True)
        run("output_shutdown", build / "xinput_output_verification.exe", [backend, "shutdown"], result=True)
        run("crossover_output_shutdown", build / "crossover_output_verification.exe", [backend, "shutdown"], result=True)
        run("page_protection_copy_on_write", build / "page_protection_verification.exe", result=True)
        run("page_protection_readonly_reproduces_fault", build / "page_protection_verification.exe", ["readonly"], result=True)
        run("motor_headroom_frame_slot", build / "motor_headroom_slot_verification.exe")
        run("motor_headroom_foreign_slot", build / "motor_headroom_slot_verification.exe", ["foreign"])
        run("motor_headroom_initialize_failure", build / "motor_headroom_slot_verification.exe", ["initialize"])
        run("motor_headroom_failed_readback", build / "motor_headroom_slot_verification.exe", ["readback"])
        run("motor_headroom_rollback_retry", build / "motor_headroom_slot_verification.exe", ["readback-retry"])
        run("motor_headroom_writecopy", build / "motor_headroom_slot_verification.exe", ["writecopy"])
        run("motor_headroom_writecopy_conflict", build / "motor_headroom_slot_verification.exe", ["writecopy-conflict"])
        run("dinput_controlled", build / "dinput_proxy_verification.exe",
            [windows(build / "verification/dinput/dinput8.dll"), "controlled"], result=True, status_build=identity)
        run("dinput_system", build / "dinput_proxy_verification.exe",
            [windows(build / "restoration-dinput8/dinput8.dll"), "system"], result=True, status_build=identity)
        run("dinput_crossover", build / "dinput_proxy_verification.exe",
            [windows(build / "crossover-dinput8/dinput8.dll"), "system"], result=True, status_build=identity)
        chain = owned / "chain"
        chain.mkdir()
        shutil.copyfile(build / "restoration-dinput8-chain/dinput8.dll", chain / "dinput8.dll")
        shutil.copyfile(build / "verification/dinput/backend/ed_real_dinput8.dll", chain / "dinput8_previous.dll")
        run("dinput_chain", build / "dinput_proxy_verification.exe", [windows(chain / "dinput8.dll"), "chain"],
            result=True, status_build=identity)
        chain_min = owned / "chain-minimal"
        chain_min.mkdir()
        shutil.copyfile(build / "restoration-dinput8-chain/dinput8.dll", chain_min / "dinput8.dll")
        shutil.copyfile(build / "verification/dinput/minimal/dinput8_minimal_mock.dll", chain_min / "dinput8_previous.dll")
        run("dinput_chain_minimal", build / "dinput_proxy_verification.exe",
            [windows(chain_min / "dinput8.dll"), "chain-minimal"], result=True, status_build=identity)
        ini_root = owned / "ini-chain-root"
        ini_root.mkdir()
        shutil.copyfile(build / "restoration-dinput8/dinput8.dll", ini_root / "dinput8.dll")
        shutil.copyfile(build / "verification/dinput/backend/ed_real_dinput8.dll", ini_root / "dinput8_custommod.dll")
        (ini_root / "nhoe.ini").write_text("[Proxy]\r\nChainDll=dinput8_custommod.dll\r\n")
        run("dinput_ini_chain_root", build / "dinput_proxy_verification.exe",
            [windows(ini_root / "dinput8.dll"), "ini-chain:dinput8_custommod.dll"], result=True, status_build=identity)
        ini_sub = owned / "ini-chain-subfolder"
        (ini_sub / "inputchain").mkdir(parents=True)
        shutil.copyfile(build / "restoration-dinput8/dinput8.dll", ini_sub / "dinput8.dll")
        shutil.copyfile(build / "verification/dinput/backend/ed_real_dinput8.dll",
                        ini_sub / "inputchain/dinput8_devreorder.dll")
        (ini_sub / "nhoe.ini").write_text("[Proxy]\r\nChainDll=inputchain/dinput8_devreorder.dll\r\n")
        run("dinput_ini_chain_subfolder", build / "dinput_proxy_verification.exe",
            [windows(ini_sub / "dinput8.dll"), "ini-chain:dinput8_devreorder.dll"], result=True, status_build=identity)
        ini_min = owned / "ini-chain-minimal"
        (ini_min / "inputchain").mkdir(parents=True)
        shutil.copyfile(build / "restoration-dinput8/dinput8.dll", ini_min / "dinput8.dll")
        shutil.copyfile(build / "verification/dinput/minimal/dinput8_minimal_mock.dll",
                        ini_min / "inputchain/dinput8_minimal.dll")
        (ini_min / "nhoe.ini").write_text("[Proxy]\r\nChainDll=inputchain/dinput8_minimal.dll\r\n")
        run("dinput_ini_chain_minimal", build / "dinput_proxy_verification.exe",
            [windows(ini_min / "dinput8.dll"), "ini-chain-minimal:dinput8_minimal.dll"], result=True, status_build=identity)
        ini_bad = owned / "ini-chain-fallback"
        (ini_bad / "inputchain").mkdir(parents=True)
        shutil.copyfile(build / "restoration-dinput8/dinput8.dll", ini_bad / "dinput8.dll")
        shutil.copyfile(build / "restoration-dinput8/dinput8.dll", ini_bad / "dinput8_nhoe_copy.dll")
        shutil.copyfile(build / "verification/dinput/backend/ed_real_dinput8.dll", ini_bad / "inputchain/dinput8.dll")
        (ini_bad / "nhoe.ini").write_text("[Proxy]\r\nChainDll=../escape.dll\r\n")
        run("dinput_ini_chain_invalid_fallback", build / "dinput_proxy_verification.exe",
            [windows(ini_bad / "dinput8.dll"), "system"], result=True, status_build=identity)
        (ini_bad / "nhoe.ini").write_text("[Proxy]\r\nChainDll=dinput8_missing.dll\r\n")
        run("dinput_ini_chain_missing_fallback", build / "dinput_proxy_verification.exe",
            [windows(ini_bad / "dinput8.dll"), "system"], result=True, status_build=identity)
        (ini_bad / "nhoe.ini").write_text("[Proxy]\r\nChainDll=dinput8_nhoe_copy.dll\r\n")
        run("dinput_ini_chain_nhoe_fallback", build / "dinput_proxy_verification.exe",
            [windows(ini_bad / "dinput8.dll"), "system"], result=True, status_build=identity)
        (ini_bad / "nhoe.ini").write_text("[Proxy]\r\nChainDll=inputchain/dinput8.dll\r\n")
        run("dinput_ini_chain_subfolder_dinput8_fallback", build / "dinput_proxy_verification.exe",
            [windows(ini_bad / "dinput8.dll"), "system"], result=True, status_build=identity)
        if args.vr_build:
            vr = args.vr_build.resolve()
            vr_identity = build_identity(vr / "core/generated/edup_build_identity.hpp")
            run("dinput_vr", build / "dinput_proxy_verification.exe",
                [windows(vr / "experimental-proxy/dinput8.dll"), "system"], result=True, status_build=vr_identity)
            vr_chain = owned / "vr-chain"
            vr_chain.mkdir()
            shutil.copyfile(vr / "experimental-chain-proxy/dinput8.dll", vr_chain / "dinput8.dll")
            shutil.copyfile(chain / "dinput8_previous.dll", vr_chain / "dinput8_previous.dll")
            run("dinput_vr_chain", build / "dinput_proxy_verification.exe",
                [windows(vr_chain / "dinput8.dll"), "chain"], result=True, status_build=vr_identity)
            run("vr_mirror", vr / "vr_mirror_verification.exe", [backend, "verified"], result=True)
            run("vr_broker", vr / "vr_broker_verification.exe")
            run("vr_auto_launch_no_hmd_probe", vr / "vr_auto_launch_verification.exe",
                [windows(vr / "verification/vr-auto-launch/openvr_api.dll")], result=True)
            verify_steamvr_start(prefix, env, vr, owned)
            runs.append({"name": "steamvr_runtime_preflight", "returncode": 0})
            print("PASS steamvr_runtime_preflight", flush=True)
    report = {"passed": True, "scope": "Owned API/controller fixtures only; no game, headset or motor output.", "runs": runs}
    (build / "owned-verification.json").write_text(json.dumps(report, indent=2) + "\n")
    print("PASS", len(runs), "synthetic boundary checks")


if __name__ == "__main__":
    main()
