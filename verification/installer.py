#!/usr/bin/env python3
"""Run the installer through its CLI in a synthetic game and Steam library."""

import argparse
import hashlib
import json
import os
import shutil
from pathlib import Path
import struct
import sys
import subprocess
import tempfile
import zipfile

GAME_FILES = (
    "dinput8.dll", "GameInputRedist.dll", "GameInputRawInputProxy.exe", "nhoe.ini",
    "ed-vr-haptics/ed-vr-openxr.dll", "ed-vr-haptics/ed-vr-openxr.json",
    "ed-vr-haptics/resources/actions.json", "ed-vr-haptics/resources/bindings_generic.json",
    "ed-vr-haptics/resources/bindings_knuckles.json", "ed-vr-haptics/resources/bindings_oculus_touch.json",
    "ed-vr-haptics/resources/bindings_vive_controller.json", "ed-vr-haptics/resources/haptics.vrmanifest",
)
PLATFORM_FILES = {
    "windows-x64": ("ed-vr-haptics.exe", "openvr_api.dll"),
    "linux-proton-x64": ("ed-vr-haptics", "libed-vr-openxr.so", "libopenvr_api.so", "launch-with-vr.sh"),
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def fake_pe(proxy=False, chain=False, major=4, identity=True):
    # The fixture supplies PE headers and import/export data. It has no executable code.
    data = bytearray(1024)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 60, 128)
    struct.pack_into("<IHH12xHH", data, 128, 0x4550, 0x8664, 1, 240, 0x2000 if proxy else 0)
    struct.pack_into("<H", data, 152, 0x20B)
    struct.pack_into("<I", data, 152 + 108, 16)
    data[392:400] = b".rdata\0\0" if proxy or not identity else b".rsrc\0\0\0"
    struct.pack_into("<IIII", data, 400, 512, 4096, 512, 512)
    if not proxy and identity:
        version = "VS_VERSION_INFO\0".encode("utf-16le")
        name = "Elite Dangerous: Odyssey\0".encode("utf-16le")
        data[520:520 + len(version)] = version
        struct.pack_into("<6I", data, 552, 0xfeef04bd, 65536, 0, 0, major << 16, 0)
        data[600:600 + len(name)] = name
    if proxy:
        struct.pack_into("<II", data, 152 + 112, 4096, 128)
        struct.pack_into("<I", data, 512 + 24, 1)
        struct.pack_into("<I", data, 512 + 32, 4096 + 64)
        struct.pack_into("<I", data, 512 + 64, 4096 + 72)
        name = b"EdRumbleRestorationGetStatus\0"
        data[584:584 + len(name)] = name
    if chain:
        struct.pack_into("<II", data, 152 + 120, 4096 + 128, 40)
        struct.pack_into("<I", data, 512 + 128 + 12, 4096 + 200)
        name = b"ed_rumble_dinput8_previous.dll\0"
        data[712:712 + len(name)] = name
    return bytes(data)


def release(path, platform, version, *, missing_hash=False, traversal=False, legacy=False):
    files = {f"Copy-to-game/{name}": f"fixture file {name} {version}\n".encode() for name in GAME_FILES}
    for name in PLATFORM_FILES[platform]:
        files[f"Copy-to-game/ed-vr-haptics/{name}"] = f"fixture file {name} {version}\n".encode()
    files["Copy-to-game/dinput8.dll"] = fake_pe()
    files["Existing-chain/dinput8.dll"] = fake_pe(proxy=True, chain=True)
    files["Copy-to-game/ed-vr-haptics/ed-vr-openxr.json"] = b'{"api_layer":{"name":"XR_APILAYER_ED_haptics","library_path":"./ed-vr-openxr.dll"}}'
    config_name = "ed-onfoot-haptics.ini" if legacy else "nhoe.ini"
    if legacy:
        files["Copy-to-game/" + config_name] = files.pop("Copy-to-game/nhoe.ini")
    files["INSTALL.txt"] = b"Installer fixture\n"
    for name in ("GameInput", "MinHook", "OpenVR", "OpenXR"):
        files[f"notices/{name}.txt"] = b"Fixture notice\n"
    if traversal:
        files["../escaped.dll"] = files.pop("notices/OpenXR.txt")
    hashes = {name: sha(data) for name, data in files.items()}
    if missing_hash:
        hashes["Copy-to-game/dinput8.dll"] = "0" * 64
    manifest = {
        "schema": 2, "profile": "edup-nhoe", "version": version, "platform": platform,
        "preserve_existing": [config_name, "ed-vr-haptics.ini"],
        "supplied_files_sha256": hashes,
    }
    if not legacy:
        manifest["source_commit"] = "0" * 40
    files["manifest.json"] = json.dumps(manifest).encode()
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as archive:
        for name, data in files.items():
            archive.writestr(name, data)


class Installer:
    def __init__(self, binary, root, wine=False, extract=False):
        self.prefix = [shutil.which("wine64") or "wine"] if wine else []
        self.binary = binary
        self.wine = wine
        self.env = {**os.environ, "HOME": str(root / "home"),
                    "XDG_DATA_HOME": str(root / "data"), "XDG_CACHE_HOME": str(root / "cache"),
                    "XDG_CONFIG_HOME": str(root / "config")}
        Path(self.env["HOME"]).mkdir()
        if wine:
            self.env.update(WINEPREFIX=str(root / "wine"), WINEDEBUG="-all", WINEARCH="win64",
                            WINEDLLOVERRIDES="winemenubuilder.exe=d")
        if extract:
            self.env["APPIMAGE_EXTRACT_AND_RUN"] = "1"

    def args(self, items):
        def argument(item):
            text = str(item)
            return "Z:" + text.replace("/", "\\") if self.wine and isinstance(item, Path) else text
        return [argument(item) for item in items]

    def call(self, *args, status=0, contains=None):
        process = subprocess.run([*self.prefix, str(self.binary), *self.args(args)], env=self.env,
                                 capture_output=True, text=True, encoding="utf-8", timeout=110)
        assert process.returncode == status, (args, process.returncode, process.stdout, process.stderr)
        if contains:
            assert contains in process.stderr or contains in process.stdout, (args, process.stdout, process.stderr)
        return process.stdout

    def json(self, *args, **kwargs):
        return json.loads(self.call(*args, **kwargs))


def fixture_game(folder):
    game = folder / "Products/elite-dangerous-odyssey-64"
    game.mkdir(parents=True)
    (game / "EliteDangerous64.exe").write_bytes(fake_pe())
    return game


def steam_fixture(root, game):
    steam = root / "data/Steam"
    library = root / "secondary library"
    manifest = library / "steamapps/appmanifest_359320.acf"
    manifest.parent.mkdir(parents=True)
    manifest.write_text('"AppState" {"appid" "359320" "installdir" "Elite Dangerous"}')
    libraries = steam / "steamapps/libraryfolders.vdf"
    libraries.parent.mkdir(parents=True)
    libraries.write_text(f'"libraryfolders" {{"1" {{"path" "{library}"}}}}')
    (library / "steamapps/common").mkdir()
    (library / "steamapps/common/Elite Dangerous").symlink_to(game.parent.parent, target_is_directory=True)
    config = steam / "userdata/123/config/localconfig.vdf"
    config.parent.mkdir(parents=True)
    return steam, config


def assert_blocked_while_steam_running(installer, command, *args):
    with subprocess.Popen([sys.executable, "-c",
                          "import ctypes,time; ctypes.CDLL(None).prctl(15,b'steam',0,0,0); "
                          "print('ready',flush=True); time.sleep(30)"],
                          stdout=subprocess.PIPE, text=True) as process:
        try:
            assert process.stdout.readline().strip() == "ready"
            installer.call(command, *args, status=1, contains="Exit Steam")
        finally:
            process.terminate()


def test_vr_wrapper(root, wrapper):
    launcher = (
        "import json, os, sys; "
        "print(json.dumps([sys.argv[1:], os.getcwd(), os.environ['WINEDLLOVERRIDES'], sys.stdin.read()])); "
        "sys.exit(23)"
    )
    result = subprocess.run(
        ["bash", str(wrapper), sys.executable, "-c", launcher, "/steam", "arg with spaces", "/vr"],
        cwd=root, env={**os.environ, "WINEDLLOVERRIDES": "d3d11=n,b;dinput8=n,b"},
        input="launcher input\n", capture_output=True, text=True, timeout=10,
    )
    assert result.returncode == 23, result
    assert json.loads(result.stdout) == [
        ["/steam", "arg with spaces", "/vr"], str(root), "d3d11=n,b;dinput8=n,b", "launcher input\n",
    ], result


def test_steam(installer, steam, config, game, package):
    template = (b'"UserLocalConfigStore"\r\n{\r\n"Software" {"Valve" {"Steam" {"apps" {'
                b'"359320" {"LaunchOptions" "@VALUE@"\r\n  "Controller" "preserve \\"quotes\\""\r\n}'
                b'\r\n"100" {"LaunchOptions" "other-app" "#Action_Foo" "bar" "" "empty-key"}}}}}}\r\n')
    original = b'PROTON_LOG=1 WINEDLLOVERRIDES=\\"dxgi=n,b\\" gamemoderun mangohud %command% /vr'
    config.write_bytes(template.replace(b"@VALUE@", original))
    command = ("--game", game, "--steam-root", steam, "--account", "123")

    assert_blocked_while_steam_running(installer, "steam-preview", *command, "--vr")

    conflict = template.replace(b"@VALUE@", b"WINEDLLOVERRIDES=dinput8=b %command%")
    config.write_bytes(conflict)
    installer.call("steam-preview", *command, status=1, contains="different dinput8 override")
    assert config.read_bytes() == conflict
    config.write_bytes(template.replace(b"@VALUE@", original))
    preview = installer.json("steam-preview", *command, "--vr")
    expected = f"PROTON_LOG=1 WINEDLLOVERRIDES='dxgi=n,b;dinput8=n,b' gamemoderun mangohud bash '{game}/ed-vr-haptics/launch-with-vr.sh' %command% /vr"
    assert preview["after"] == expected, preview
    installer.call("steam-apply", *command, "--vr", "--expect", "wrong", status=1, contains="confirmation hash")
    installer.call("steam-apply", *command, "--vr", "--expect", preview["confirm"])
    assert config.read_bytes() == template.replace(b"@VALUE@", expected.encode())
    backups = list(config.parent.glob("localconfig.vdf.edup-nhoe.bak.*"))
    assert len(backups) == 1 and backups[0].read_bytes() == template.replace(b"@VALUE@", original)
    assert_blocked_while_steam_running(installer, "uninstall", "--game", game)
    assert (game / "dinput8.dll").is_file()
    assert config.read_bytes() == template.replace(b"@VALUE@", expected.encode())

    other = fixture_game(game.parents[2] / "Other Elite installation")
    installer.call("install", "--game", other, "--from-zip", package)
    installer.call("steam-preview", "--game", other, "--steam-root", steam, "--account", "123",
                   status=1, contains="Another game folder")
    installer.call("uninstall", "--game", other)

    # A wrapper added after the EDUP-NHOE command stays in place when switching modes.
    config.write_bytes(config.read_bytes().replace(b"%command% /vr", b"other-wrapper %command% /vr"))
    next_edit = installer.json("steam-preview", *command)
    installer.call("steam-apply", *command, "--expect", next_edit["confirm"])
    new = config.read_bytes().replace(b"other-app", b"new-other-value").replace(b"%command% /vr", b"%command% /vr /autoquit")
    config.write_bytes(new)
    installer.call("uninstall", "--game", game)
    script = game / "ed-vr-haptics/launch-with-vr.sh"
    launch = subprocess.run(["bash", str(script), "/bin/sh", "-c", "exit 23"], check=False)
    assert launch.returncode == 23
    assert not (game / "ed-vr-haptics/ed-vr-haptics").exists()
    preserved = template.replace(b"other-app", b"new-other-value")
    assert config.read_bytes() == preserved.replace(
        b"@VALUE@", b"PROTON_LOG=1 WINEDLLOVERRIDES='dxgi=n,b' gamemoderun mangohud other-wrapper %command% /vr /autoquit"
    ), config.read_bytes()


def test_profile_reset(installer, steam, config, game, release):
    original = config.read_bytes()
    game_exe = game / "EliteDangerous64.exe"
    owner = config.parent / ".edup-nhoe-359320-owner"
    command = ("--game", game, "--steam-root", steam, "--account", "123")

    for reset_type in ("removed_file", "removed_app", "empty_options"):
        config.write_bytes(original)
        game_exe.write_bytes(fake_pe())
        installer.call("install", "--game", game, "--from-zip", release)
        preview = installer.json("steam-preview", *command)
        installer.call("steam-apply", *command, "--expect", preview["confirm"])
        assert owner.is_file()

        # Simulate a crash after Steam intent was saved but before a mode switch completed.
        receipt_file = game / "ed-vr-haptics/.edup-nhoe-receipt.json"
        receipt = json.loads(receipt_file.read_text())
        record = receipt["steam"][str(config)]
        receipt["pending_steam"] = {
            "record": {**record, "after": "WINEDLLOVERRIDES=dinput8=n,b %command% /alternate"},
            "file": str(config), "before_hash": sha(config.read_bytes()),
            "after_hash": "0" * 64, "attempt_before": record["after"],
        }
        receipt_file.write_text(json.dumps(receipt))
        reset = b'"UserLocalConfigStore" {"Software" {"Valve" {"Steam" {"apps" {"100" {"LaunchOptions" "other"}}}}}}'
        if reset_type == "removed_file":
            config.unlink()
            game_exe.unlink()
        else:
            if reset_type == "empty_options":
                reset = reset.replace(b'"100"', b'"359320"').replace(b'"other"', b'""')
            config.write_bytes(reset)
        installer.call("recover", "--game", game)
        assert not installer.json("status", "--game", game)["recovery_pending"]
        assert not owner.exists()
        installer.call("uninstall", "--game", game, "--remove-vr-wrapper")
        assert not (game / "dinput8.dll").exists()
        assert not (game / "ed-vr-haptics/launch-with-vr.sh").exists()
        if reset_type == "removed_file":
            assert not config.exists()
        else:
            assert config.read_bytes() == reset


def suite(installer, root, platform, bundled):
    game = fixture_game(root / "Elite install")
    if bundled:
        installer.call("install", "--game", game)
        installer.call("verify", "--game", game, contains='"verified": true')
        installer.call("uninstall", "--game", game)
        assert not (game / "dinput8.dll").exists()
        return

    legacy = game.parent / "elite-dangerous-64"
    legacy.mkdir()
    (legacy / "EliteDangerous64.exe").write_bytes(fake_pe(major=3))
    invalid_game = fixture_game(root / "Invalid install")
    (invalid_game / "EliteDangerous64.exe").write_bytes(fake_pe(identity=False))
    installer.call("inspect", "--game", invalid_game, status=1, contains="exact Live folder")
    assert installer.json("inspect", "--game", game.parent.parent)["build"].startswith("Live build.")
    installer.call("inspect", "--game", legacy, status=1, contains="Legacy 3.8")

    older = root / "older.zip"
    newer = root / "newer.zip"
    invalid = root / "invalid.zip"
    release(older, platform, "0.13.0-preview.1")
    release(newer, platform, "0.13.0-preview.2")
    for command in ("install", "repair"):
        installer.call(command, "--game", legacy, "--from-zip", older, status=1, contains="Legacy 3.8")
    assert not (legacy / "dinput8.dll").exists()
    release(invalid, platform, "0.13.0-preview.2", traversal=True)
    installer.call("install", "--game", game, "--from-zip", invalid, status=1, contains="Unexpected")
    assert not (game / "dinput8.dll").exists()
    release(invalid, platform, "0.13.0-preview.2", missing_hash=True)
    installer.call("install", "--game", game, "--from-zip", invalid, status=1, contains="release checksum")
    assert not (game / "dinput8.dll").exists()

    proxy = game / "dinput8.dll"
    foreign = b"synthetic foreign DirectInput proxy"
    proxy.write_bytes(foreign)
    ini = game / "nhoe.ini"
    user_config = b"[SCO]\r\nEnabled=0\r\n"
    ini.write_bytes(user_config)
    installer.call("install", "--game", game, "--from-zip", older, status=1, contains="Another dinput8.dll")
    assert proxy.read_bytes() == foreign
    assert not (game / "dinput8.dll.edup-nhoe-backup").exists()
    installer.call("install", "--game", game, "--from-zip", older, "--replace-foreign")
    assert proxy.read_bytes() == fake_pe()
    assert ini.read_bytes() == user_config
    assert installer.json("status", "--game", game)["version"] == "0.13.0-preview.1"
    assert installer.json("verify", "--game", game) == {"verified": True, "problems": []}

    installer.call("install", "--game", game, "--from-zip", newer)
    redist = game / "GameInputRedist.dll"
    redist.unlink()
    assert installer.json("verify", "--game", game, status=2)["problems"] == ["Missing GameInputRedist.dll"]
    installer.call("repair", "--game", game, "--from-zip", newer)
    assert redist.read_bytes() == b"fixture file GameInputRedist.dll 0.13.0-preview.2\n"
    assert ini.read_bytes() == user_config
    proxy.write_bytes(b"corrupted installed proxy")
    installer.call("repair", "--game", game, "--from-zip", newer)
    assert proxy.read_bytes() == fake_pe()
    other_proxy = bytearray(fake_pe(proxy=True))
    other_proxy[584:588] = b"Else"
    proxy.write_bytes(other_proxy)
    installer.call("repair", "--game", game, "--from-zip", newer, status=1, contains="Another dinput8.dll")
    assert proxy.read_bytes() == other_proxy
    proxy.unlink()
    installer.call("repair", "--game", game, "--from-zip", newer)

    if platform == "linux-proton-x64":
        test_vr_wrapper(root, Path(__file__).resolve().parents[1] / "vr/launch-with-vr.sh")
        steam, config = steam_fixture(root, game)
        detected = installer.json("detect")
        assert len(detected) == 2 and all(item["launcher"] == "Steam" for item in detected), detected
        destination = root / "data/openxr/1/api_layers/implicit.d/ed-vr-haptics.json"
        destination.parent.mkdir(parents=True)
        destination.write_bytes(b'{"api_layer":{"name":"unrelated","library_path":"/foreign.so"}}')
        installer.call("openxr", "--game", game, status=1, contains="belongs to another installation")
        assert b"/foreign.so" in destination.read_bytes()
        destination.unlink()
        # Adopting an identical pre-existing manual manifest records OpenXR in the receipt and preserves it on uninstall.
        manual_layer = json.loads((game / "ed-vr-haptics/ed-vr-openxr.json").read_text())
        manual_layer["api_layer"]["library_path"] = str(game / "ed-vr-haptics/libed-vr-openxr.so")
        destination.write_text(json.dumps(manual_layer, indent=2) + "\n")
        installer.call("openxr", "--game", game, contains='"registered": true')
        installer.call("openxr", "--game", game, "--disable", contains='"registered": false')
        assert destination.is_file(), "removing adopted manual OpenXR registration must preserve pre-existing manifest"
        destination.unlink()
        installer.call("openxr", "--game", game)
        assert json.loads(destination.read_bytes())["api_layer"]["library_path"] == str(game / "ed-vr-haptics/libed-vr-openxr.so")
        test_steam(installer, steam, config, game, newer)
        assert not destination.exists()
        recovery_game = fixture_game(root / "Recovery install")
        test_profile_reset(installer, steam, config, recovery_game, newer)
    else:
        installer.call("openxr", "--game", game, contains='"registered": true')
        installer.call("uninstall", "--game", game)
    assert proxy.read_bytes() == foreign
    assert ini.read_bytes() == user_config
    assert not redist.exists()
    assert not (game / "dinput8.dll.edup-nhoe-backup").exists()

    # Verify that a pre-installer preview can be installed and upgraded with its settings preserved.
    proxy.unlink()
    ini.unlink()
    earlier_preview = root / "previous-preview.zip"
    release(earlier_preview, platform, "0.12.1-preview.8", legacy=True)
    installer.call("install", "--game", game, "--from-zip", earlier_preview)
    legacy_ini = game / "ed-onfoot-haptics.ini"
    legacy_ini.write_bytes(b"[Legacy settings]\nEnabled=0\n")
    installer.call("install", "--game", game, "--from-zip", newer)
    assert legacy_ini.read_bytes() == b"[Legacy settings]\nEnabled=0\n"
    assert ini.read_bytes() == legacy_ini.read_bytes()
    installer.call("uninstall", "--game", game, "--remove-config")
    assert ini.read_bytes() == b"[Legacy settings]\nEnabled=0\n"

    # A manual install's customized support files are protected during upgrade.
    proxy.write_bytes(fake_pe(proxy=True, chain=True))
    for name in ("ed_rumble_dinput8_previous.dll", "elite_dinput8.dll"):
        (game / name).write_bytes(fake_pe(proxy=True))
    customization = game / "ed-vr-haptics/resources/actions.json"
    customization.parent.mkdir(parents=True, exist_ok=True)
    customization.write_bytes(b"custom actions")
    installer.call("install", "--game", game, "--from-zip", newer, status=1,
                   contains="A file from another installation")
    assert customization.read_bytes() == b"custom actions"
    assert proxy.read_bytes() == fake_pe(proxy=True, chain=True)
    customization.unlink()

    # An owned chain uses the chain release member and keeps both bootstrap files.
    installer.call("install", "--game", game, "--from-zip", newer)
    assert installer.json("status", "--game", game)["proxy"] == "chain"
    installer.call("uninstall", "--game", game)
    assert not proxy.exists()
    assert (game / "elite_dinput8.dll").read_bytes() == fake_pe(proxy=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--wine", action="store_true")
    parser.add_argument("--appimage", action="store_true")
    parser.add_argument("--bundled", action="store_true")
    args = parser.parse_args()
    fixtures = Path(__file__).resolve().parents[1] / "build/installer-fixtures"
    fixtures.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="nhoe-installer-", dir=fixtures) as temporary:
        root = Path(temporary)
        if args.wine:
            try:
                suite(Installer(args.binary.resolve(), root, wine=True), root, "windows-x64", args.bundled)
            finally:
                env = {**os.environ, "WINEPREFIX": str(root / "wine"), "WINEDEBUG": "-all"}
                server = shutil.which("wineserver") or shutil.which("wineserver64")
                if server:
                    subprocess.run([server, "-k"], env=env, check=False, timeout=30)
                elif Path("/usr/lib/x86_64-linux-gnu/wine/wineserver").is_file():
                    server = "/usr/lib/x86_64-linux-gnu/wine/wineserver"
                    subprocess.run([server, "-k"], env=env, check=False, timeout=30)
                    subprocess.run([server, "-w"], env=env, check=False, timeout=30)
                elif shutil.which("wineboot"):
                    subprocess.run(["wineboot", "--shutdown"], env=env, check=False, timeout=30)
        else:
            suite(Installer(args.binary.resolve(), root, extract=args.appimage), root,
                  "windows-x64" if os.name == "nt" else "linux-proton-x64", args.bundled)
    print("PASS installer lifecycle, ownership, checksums and platform integration")


if __name__ == "__main__":
    main()
