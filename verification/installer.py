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
import tarfile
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


def fake_pe(proxy=False, chain=False, major=4, identity=True, *, dll=False, dinput8=False,
            chain_target="dinput8_previous.dll", tag=b""):
    # The fixture supplies PE headers and import/export data. It has no executable code.
    is_dll = proxy or dll or dinput8 or chain
    data = bytearray(1024)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 60, 128)
    struct.pack_into("<IHH12xHH", data, 128, 0x4550, 0x8664, 1, 240, 0x2000 if is_dll else 0)
    struct.pack_into("<H", data, 152, 0x20B)
    struct.pack_into("<I", data, 152 + 108, 16)
    data[392:400] = b".rdata\0\0" if is_dll or not identity else b".rsrc\0\0\0"
    struct.pack_into("<IIII", data, 400, 512, 4096, 512, 512)
    if not is_dll and identity:
        version = "VS_VERSION_INFO\0".encode("utf-16le")
        name = "Elite Dangerous: Odyssey\0".encode("utf-16le")
        data[520:520 + len(version)] = version
        struct.pack_into("<6I", data, 552, 0xfeef04bd, 65536, 0, 0, major << 16, 0)
        data[600:600 + len(name)] = name
    exports = []
    if proxy:
        exports.append(b"EdRumbleRestorationGetStatus")
    if proxy or dinput8:
        exports.append(b"DirectInput8Create")
    if exports:
        struct.pack_into("<II", data, 152 + 112, 4096, 128)
        struct.pack_into("<I", data, 512 + 24, len(exports))
        struct.pack_into("<I", data, 512 + 32, 4096 + 64)
        string_rva = 4096 + 64 + 4 * len(exports)
        for index, symbol in enumerate(exports):
            struct.pack_into("<I", data, 512 + 64 + 4 * index, string_rva)
            file_offset = 512 + (string_rva - 4096)
            data[file_offset:file_offset + len(symbol) + 1] = symbol + b"\0"
            string_rva += len(symbol) + 1
    if chain:
        struct.pack_into("<II", data, 152 + 120, 4096 + 160, 40)
        struct.pack_into("<I", data, 512 + 160 + 12, 4096 + 220)
        name = chain_target.encode("ascii") + b"\0"
        data[512 + 220:512 + 220 + len(name)] = name
    if tag:
        data[-len(tag):] = tag
    return bytes(data)


def release(path, platform, version, *, missing_hash=False, traversal=False, legacy=False,
            chain_target="dinput8_previous.dll", settings=None):
    files = {f"Copy-to-game/{name}": f"fixture file {name} {version}\n".encode() for name in GAME_FILES}
    for name in PLATFORM_FILES[platform]:
        files[f"Copy-to-game/ed-vr-haptics/{name}"] = f"fixture file {name} {version}\n".encode()
    files["Copy-to-game/dinput8.dll"] = fake_pe(proxy=True)
    files["Existing-chain/dinput8.dll"] = fake_pe(proxy=True, chain=True, chain_target=chain_target)
    files["Copy-to-game/nhoe.ini"] = f"[Controller]\r\nDeviceId=auto\r\n[Proxy]\r\nChainDll=none\r\n; fixture {version}\r\n".encode()
    if settings:
        files["Copy-to-game/nhoe.ini"] = settings
    files["Copy-to-game/ed-vr-haptics/ed-vr-openxr.json"] = b'{"api_layer":{"name":"XR_APILAYER_ED_haptics","library_path":"./ed-vr-openxr.dll"}}'
    config_name = "ed-onfoot-haptics.ini" if legacy else "nhoe.ini"
    if legacy:
        files["Copy-to-game/" + config_name] = f"fixture file {config_name} {version}\n".encode()
        files.pop("Copy-to-game/nhoe.ini")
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


def test_installer_update(installer, root, platform, newer):
    windows = platform == "windows-x64"
    folder = root / "portable/usr/bin"
    folder.mkdir(parents=True)
    exe = folder / ("installer.exe" if windows else "edup-nhoe-installer")
    probe = installer.binary.with_name("installer_update_verification" + exe.suffix)
    shutil.copyfile(Path(__file__).parents[1] / "config/nhoe.ini", folder / "nhoe.ini")
    shutil.copyfile(probe, exe)
    exe.chmod(0o755)
    original = exe.read_bytes()
    releases = []
    for version in ("0.14.0", "0.15.0", "0.16.0-preview.1"):
        assets = []
        for suffix in ("-win64.exe", "-linux-x86_64.tar.gz", "-x86_64.AppImage"):
            name = "EDUP-NHOE-Installer-" + version + suffix
            for asset in (name, name + ".sha256"):
                url = f"https://github.com/Fenris159/EDUP-NHOE/releases/download/v{version}/{asset}"
                assets.append(dict(name=asset, size=50, state="uploaded", browser_download_url=url,
                                   digest=None if version == "0.15.0" else "sha256:" + "a" * 64))
        releases.append(dict(tag_name="v" + version, draft=False, prerelease="preview" in version, assets=assets))
    (folder / "releases.json").write_text(json.dumps(releases))
    env = dict(installer.env, APPIMAGE=str(root / "unrelated.AppImage"), APPDIR=str(root / "other"))
    candidate = folder / "candidate"
    if windows:
        env.update(TEMP=installer.args([folder])[0], TMP=installer.args([folder])[0])
        (folder / (".edup-nhoe-" + sha(original) + ".old")).write_bytes(original)
        candidate.write_bytes(fake_pe())
    else:
        payload = folder.parent / "share/edup-nhoe/payload.zip"
        payload.parent.mkdir(parents=True)
        payload.write_bytes(b"prior package")
        (root / "invalid").write_bytes(b"invalid executable")
        with tarfile.open(candidate, "w:gz") as archive:
            archive.add(root / "invalid", "usr/bin/edup-nhoe-installer")
            archive.add(newer, "usr/share/edup-nhoe/payload.zip")

    def run():
        result = subprocess.run([*installer.prefix, str(exe)], env=env, capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, (result.stdout, result.stderr)
        return result.stdout.splitlines()

    output = run()
    assert output[0] == "EDUP-NHOE-Installer-0.14.0" + ("-win64.exe" if windows else "-linux-x86_64.tar.gz")
    version = next(line.split('"')[1] for line in (Path(__file__).parents[1] / "tools/package_preview.py")
                   .read_text().splitlines() if line.startswith("VERSION = "))
    assert output[1:5] == [f" installer_version={version} mod_version={mod} package_version={package}"
                           for mod, package in (("none", "none"), ("not-installed", "0.14.0"),
                                                ("unmanaged", "0.14.0"), ("0.13.0", "0.14.0"))]
    assert output[-1] == "Cannot restart the updated installer.", output
    assert exe.read_bytes() == original
    if not windows:
        assert payload.read_bytes() == b"prior package"
        image = root / "installer.AppImage"
        image.write_bytes(b"12345678AI\x02")
        image.chmod(0o755)
        env.update(APPIMAGE=str(image), APPDIR=str(root / "portable"))
        candidate.write_bytes(b"short")
        output = run()
        assert output[0] == "EDUP-NHOE-Installer-0.14.0-x86_64.AppImage"
        assert output[-1] == "Expected a Linux AppImage." and image.read_bytes() == b"12345678AI\x02"


def test_settings(installer, root, platform):
    game = fixture_game(root / "Settings install")
    ini = game / "nhoe.ini"
    backups = game / "nhoe-backups"
    older, newer = root / "settings-older.zip", root / "settings-newer.zip"
    first = (b"; Settings\r\n; Release: 0.30.0\r\n\r\n[OnFoot]\r\nEnabled=1\r\nStrength=60\r\nFootsteps=100\r\n"
             b"[Space]\r\nEnabled=1\r\nStrength=60\r\n[Controller]\r\nDeviceId=auto\r\n[Proxy]\r\nChainDll=none\r\n")
    second = (b"; New guide\r\n; Release: 0.31.0\r\n\r\n[OnFoot]\r\nEnabled=1\r\nStrength=60\r\n; Quieter\r\nFootsteps=80\r\n"
              b"NewCue=100\r\n[ShipCombat]\r\nEnabled=1\r\n[ShipCombat.Weapons]\r\nTriggerStrength=100\r\n"
              b"[Space]\r\nEnabled=1\r\nStrength=60\r\n[SRV]\r\nEnabled=1\r\nStrength=60\r\n"
              b"[Controller]\r\nDeviceId=auto\r\n[Proxy]\r\nChainDll=none\r\n")
    release(older, platform, "0.30.0", settings=first)
    release(newer, platform, "0.31.0", settings=second)
    outdated = lambda: installer.json("status", "--game", game)["settings_outdated"]

    # An update keeps custom values, adds options and applies new defaults to untouched values.
    assert installer.json("install", "--game", game, "--from-zip", older) == {"installed": "0.30.0"}
    assert ini.read_bytes() == first
    custom = first.replace(b"[OnFoot]\r\nEnabled=1\r\nStrength=60", b"[OnFoot]\r\nEnabled=1\r\nstrength = 35 ; mine") + (
        b"[ShipCombat]\r\nEnabled=1\r\n[ShipCombat.Weapons]\r\nTriggerStrength=40\r\n"
        b"[SRV]\r\nEnabled=0\r\nStrength=60\r\n[Motors.test]\r\nShipMotor1=70\r\n")
    ini.write_bytes(custom)
    updated = installer.json("install", "--game", game, "--from-zip", newer)
    assert updated == {"installed": "0.31.0", "config_backup": "nhoe-backups/nhoe-0.30.0.ini"}, updated
    assert (backups / "nhoe-0.30.0.ini").read_bytes() == custom
    merged = (second.replace(b"Strength=60\r\n; Quieter", b"Strength=35\r\n; Quieter")
              .replace(b"TriggerStrength=100", b"TriggerStrength=40")
              .replace(b"[SRV]\r\nEnabled=1", b"[SRV]\r\nEnabled=0") + b"[Motors.test]\r\nShipMotor1=70\r\n")
    assert ini.read_bytes() == merged, ini.read_bytes()
    assert not outdated()

    # The same release and a repair leave the file alone, as does a file from a later release.
    for command, contents in (("install", merged), ("repair", merged),
                              ("install", merged.replace(b"0.31.0", b"0.32.0")), ("install", merged)):
        ini.write_bytes(contents)
        assert "config_backup" not in installer.json(command, "--game", game, "--from-zip", newer)
        assert ini.read_bytes() == contents
    assert len(list(backups.iterdir())) == 1

    # Resets never stop for an earlier backup or replace one.
    early = game / "nhoe.ini.edup-nhoe-backup"
    early.write_bytes(b"earlier backup")
    for name, contents in (("nhoe-0.31.0.ini", merged), ("nhoe-0.31.0-2.ini", second + b"; edited\r\n")):
        ini.write_bytes(contents)
        reset = installer.json("install", "--game", game, "--from-zip", newer, "--reset-config")
        assert reset["config_backup"] == "nhoe-backups/" + name, reset
        assert ini.read_bytes() == second and (backups / name).read_bytes() == contents
    assert "config_backup" not in installer.json("install", "--game", game, "--from-zip", newer, "--reset-config")
    ini.write_bytes(merged)
    again = installer.json("install", "--game", game, "--from-zip", newer, "--reset-config")
    assert again["config_backup"] == "nhoe-backups/nhoe-0.31.0.ini" and len(list(backups.iterdir())) == 3
    assert early.read_bytes() == b"earlier backup"

    # Files from before the release line keep every value. Effects they never mentioned stay off.
    unversioned = b"[OnFoot]\r\nEnabled=1\r\nStrength=45\r\nFootsteps=100\r\n"
    expected = (second.replace(b"Strength=60", b"Strength=45").replace(b"Footsteps=80", b"Footsteps=100")
                .replace(b"[ShipCombat]\r\nEnabled=1", b"[ShipCombat]\r\nEnabled=0")
                .replace(b"TriggerStrength=100", b"TriggerStrength=0"))
    for name, contents in (("nhoe-unversioned.ini", unversioned),
                           ("nhoe-unversioned-2.ini", b"\xff\xfe" + unversioned.decode().encode("utf-16le"))):
        ini.write_bytes(contents)
        assert outdated(), "an installer through 0.21.1 leaves the older file in place"
        assert installer.json("install", "--game", game, "--from-zip", newer)["config_backup"] == "nhoe-backups/" + name
        assert (backups / name).read_bytes() == contents
        assert ini.read_bytes() == expected, ini.read_bytes()

    # Recovery undoes an interrupted settings update, including its backup.
    stage = game / ".edup-nhoe-transaction"
    stage.mkdir()
    (stage / "before-1").write_bytes(custom)
    (stage / "journal.json").write_text(json.dumps({"schema": 1, "committed": False, "files": [
        {"path": "nhoe-backups/nhoe-0.29.0.ini", "before": "", "after": sha(custom)},
        {"path": "nhoe.ini", "before": sha(custom), "after": sha(merged)}]}))
    (backups / "nhoe-0.29.0.ini").write_bytes(custom)
    ini.write_bytes(merged)
    installer.call("recover", "--game", game)
    assert ini.read_bytes() == custom and not (backups / "nhoe-0.29.0.ini").exists() and not stage.exists()

    saved = {path.name: path.read_bytes() for path in backups.iterdir()}
    preserved = installer.json("uninstall", "--game", game, "--remove-config")["preserved"]
    assert {path.name: path.read_bytes() for path in backups.iterdir()} == saved
    assert early.read_bytes() == b"earlier backup"
    assert all(any(name in note for note in preserved) for name in ("nhoe-backups", early.name)), preserved

    # Settings the mod only reads at runtime move over too, including saved device mixes.
    ini.write_bytes(unversioned + b"[Controller]\r\nDeviceId=multi|win:00112233,v80,m0|winwing-fighter-r,100,0,0\r\n"
                    b"[VR]\r\nEnableHaptics=0\r\n[Gamepad.auto]\r\nTriggerMotors=55\r\n")
    installer.call("install", "--game", game, "--from-zip", newer)
    moved = ini.read_bytes()
    for line in (b"; Release: 0.31.0", b"DeviceId=multi|win:00112233,v80,m0|winwing-fighter-r,100,0,0",
                 b"[VR]\r\nEnableHaptics=0", b"[Gamepad.auto]\r\nTriggerMotors=55"):
        assert line in moved, moved
    installer.call("uninstall", "--game", game)

    # Settings from before nhoe.ini are upgraded as they move into it.
    ini.unlink()
    legacy = game / "ed-onfoot-haptics.ini"
    legacy.write_bytes(unversioned)
    installer.call("install", "--game", game, "--from-zip", newer)
    assert ini.read_bytes() == expected and legacy.read_bytes() == unversioned, ini.read_bytes()
    installer.call("uninstall", "--game", game)

    # An older file without [Proxy] still wires the only DirectInput mod, but a saved opt-out stays.
    (game / "dinput8_devreorder.dll").write_bytes(fake_pe(dinput8=True, tag=b"devreorder"))
    for contents, chain in ((unversioned, "dinput8_devreorder.dll"), (unversioned + b"[Proxy]\r\nChainDll=none\r\n", "none")):
        ini.write_bytes(contents)
        installer.call("install", "--game", game, "--from-zip", newer)
        assert installer.json("status", "--game", game)["saved_chain_dll"] == chain
        assert b"; Release: 0.31.0" in ini.read_bytes()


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
    test_installer_update(installer, root, platform, newer)
    test_settings(installer, root, platform)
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
    assert proxy.read_bytes() == fake_pe(proxy=True)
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
    assert proxy.read_bytes() == fake_pe(proxy=True)
    other_proxy = fake_pe(dinput8=True, tag=b"other")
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
    legacy_chain_proxy = fake_pe(proxy=True, chain=True, chain_target="ed_rumble_dinput8_previous.dll")
    foreign_shim = fake_pe(dinput8=True, tag=b"shim")
    proxy.write_bytes(legacy_chain_proxy)
    (game / "ed_rumble_dinput8_previous.dll").write_bytes(foreign_shim)
    (game / "elite_dinput8.dll").write_bytes(fake_pe(dinput8=True, tag=b"base"))
    customization = game / "ed-vr-haptics/resources/actions.json"
    customization.parent.mkdir(parents=True, exist_ok=True)
    customization.write_bytes(b"custom actions")
    installer.call("install", "--game", game, "--from-zip", newer, status=1,
                   contains="A file from another installation")
    assert customization.read_bytes() == b"custom actions"
    assert proxy.read_bytes() == legacy_chain_proxy
    assert (game / "ed_rumble_dinput8_previous.dll").read_bytes() == foreign_shim
    assert not (game / "dinput8_previous.dll").exists()
    customization.unlink()

    # Adopting a legacy chain upgrades and migrates ed_rumble_dinput8_previous.dll to dinput8_previous.dll.
    installer.call("install", "--game", game, "--from-zip", newer)
    adopted_status = installer.json("status", "--game", game)
    assert adopted_status["proxy"] == "chain"
    assert adopted_status["chain_target"] == "dinput8_previous.dll"
    assert (game / "dinput8_previous.dll").read_bytes() == foreign_shim
    assert not (game / "ed_rumble_dinput8_previous.dll").exists()
    assert installer.json("verify", "--game", game) == {"verified": True, "problems": []}
    uninstalled = installer.json("uninstall", "--game", game)
    assert not proxy.exists()
    assert (game / "dinput8_previous.dll").read_bytes() == foreign_shim
    assert (game / "elite_dinput8.dll").read_bytes() == fake_pe(dinput8=True, tag=b"base")
    assert any("dinput8_previous.dll" in note for note in uninstalled["preserved"]), uninstalled

    test_chaining(installer, root, platform, newer)


def test_chaining(installer, root, platform, newer):
    # Case A: --chain-foreign moves a valid x64 DirectInput 8 DLL to dinput8_previous.dll and restores on uninstall.
    chain_game = fixture_game(root / "Chain foreign install")
    foreign_dinput = fake_pe(dinput8=True, tag=b"foreign-mod-v1")
    (chain_game / "dinput8.dll").write_bytes(foreign_dinput)
    pre = installer.json("status", "--game", chain_game)
    assert pre["foreign_proxy"] is True and pre["can_chain_foreign"] is True, pre
    installer.call("install", "--game", chain_game, "--from-zip", newer, status=1, contains="--chain-foreign")
    installer.call("install", "--game", chain_game, "--from-zip", newer, "--chain-foreign", "--replace-foreign",
                   status=1, contains="not both")
    installer.call("install", "--game", chain_game, "--from-zip", newer, "--chain-foreign")
    post = installer.json("status", "--game", chain_game)
    assert post["proxy"] == "chain" and post["chain_target"] == "dinput8_previous.dll", post
    assert (chain_game / "dinput8_previous.dll").read_bytes() == foreign_dinput
    assert (chain_game / "dinput8.dll").read_bytes() == fake_pe(proxy=True, chain=True)
    assert installer.json("verify", "--game", chain_game) == {"verified": True, "problems": []}
    (chain_game / "dinput8_previous.dll").unlink()
    assert "Missing dinput8_previous.dll" in installer.json("verify", "--game", chain_game, status=2)["problems"]
    # Unchanged dinput8_previous.dll is restored back to dinput8.dll on uninstall.
    (chain_game / "dinput8_previous.dll").write_bytes(foreign_dinput)
    installer.call("uninstall", "--game", chain_game)
    assert (chain_game / "dinput8.dll").read_bytes() == foreign_dinput
    assert not (chain_game / "dinput8_previous.dll").exists()

    # Updating a --chain-foreign mod in place still verifies and does not block uninstall.
    installer.call("install", "--game", chain_game, "--from-zip", newer, "--chain-foreign")
    foreign_dinput_v2 = fake_pe(dinput8=True, tag=b"foreign-mod-v2")
    (chain_game / "dinput8_previous.dll").write_bytes(foreign_dinput_v2)
    assert installer.json("verify", "--game", chain_game) == {"verified": True, "problems": []}
    uninstalled_v2 = installer.json("uninstall", "--game", chain_game)
    assert not (chain_game / "dinput8.dll").exists()
    assert (chain_game / "dinput8_previous.dll").read_bytes() == foreign_dinput_v2
    assert any("Kept modified dinput8_previous.dll" in note for note in uninstalled_v2["preserved"]), uninstalled_v2

    # A foreign dinput8.dll alongside an orphaned dinput8_previous.dll blocks --replace-foreign too.
    (chain_game / "dinput8.dll").write_bytes(foreign_dinput)
    conflict_status = installer.json("status", "--game", chain_game)
    assert conflict_status["foreign_proxy"] is True
    assert conflict_status["can_chain_foreign"] is False and conflict_status["can_replace_foreign"] is False, conflict_status
    installer.call("install", "--game", chain_game, "--from-zip", newer, "--replace-foreign",
                   status=1, contains="existing chain target")
    (chain_game / "dinput8_previous.dll").unlink()

    # Removing dinput8_previous.dll manually before uninstall still allows clean uninstall.
    installer.call("install", "--game", chain_game, "--from-zip", newer, "--chain-foreign")
    (chain_game / "dinput8_previous.dll").unlink()
    uninstalled_absent = installer.json("uninstall", "--game", chain_game)
    assert not (chain_game / "dinput8.dll").exists()
    assert any("already absent" in note for note in uninstalled_absent["preserved"]), uninstalled_absent

    # Non-DirectInput foreign DLL cannot be auto-chained, only backed up and replaced.
    non_dinput = fake_pe(dll=True, dinput8=False, tag=b"not-dinput")
    (chain_game / "dinput8.dll").write_bytes(non_dinput)
    non_di_status = installer.json("status", "--game", chain_game)
    assert non_di_status["foreign_proxy"] is True and non_di_status["can_chain_foreign"] is False, non_di_status
    installer.call("install", "--game", chain_game, "--from-zip", newer, "--chain-foreign",
                   status=1, contains="cannot be chained")
    installer.call("install", "--game", chain_game, "--from-zip", newer, "--replace-foreign")
    installer.call("uninstall", "--game", chain_game)
    assert (chain_game / "dinput8.dll").read_bytes() == non_dinput

    # Legacy release ZIP keeps ed_rumble_dinput8_previous.dll; upgrading to a new ZIP migrates it atomically.
    legacy_chain_zip = root / "legacy-chain.zip"
    release(legacy_chain_zip, platform, "0.13.0-preview.1", chain_target="ed_rumble_dinput8_previous.dll")
    (chain_game / "dinput8.dll").write_bytes(foreign_dinput)
    installer.call("install", "--game", chain_game, "--from-zip", legacy_chain_zip, "--chain-foreign")
    legacy_status = installer.json("status", "--game", chain_game)
    assert legacy_status["proxy"] == "chain" and legacy_status["chain_target"] == "ed_rumble_dinput8_previous.dll"
    assert (chain_game / "ed_rumble_dinput8_previous.dll").read_bytes() == foreign_dinput
    assert installer.json("verify", "--game", chain_game) == {"verified": True, "problems": []}
    installer.call("install", "--game", chain_game, "--from-zip", newer)
    migrated_status = installer.json("status", "--game", chain_game)
    assert migrated_status["proxy"] == "chain" and migrated_status["chain_target"] == "dinput8_previous.dll"
    assert (chain_game / "dinput8_previous.dll").read_bytes() == foreign_dinput
    assert not (chain_game / "ed_rumble_dinput8_previous.dll").exists()
    installer.call("uninstall", "--game", chain_game)
    assert (chain_game / "dinput8.dll").read_bytes() == foreign_dinput
    (chain_game / "dinput8.dll").unlink()

    # Broken standalone install alongside an orphaned legacy chain target is flagged by verify and healed on repair.
    installer.call("install", "--game", chain_game, "--from-zip", newer)
    (chain_game / "ed_rumble_dinput8_previous.dll").write_bytes(foreign_dinput)
    orphan_verify = installer.json("verify", "--game", chain_game, status=2)
    assert any("ed_rumble_dinput8_previous.dll" in p for p in orphan_verify["problems"]), orphan_verify
    installer.call("repair", "--game", chain_game, "--from-zip", newer)
    healed = installer.json("status", "--game", chain_game)
    assert healed["proxy"] == "chain" and healed["chain_target"] == "dinput8_previous.dll", healed
    assert (chain_game / "dinput8_previous.dll").read_bytes() == foreign_dinput
    assert not (chain_game / "ed_rumble_dinput8_previous.dll").exists()
    assert installer.json("verify", "--game", chain_game) == {"verified": True, "problems": []}
    installer.call("uninstall", "--game", chain_game)
    (chain_game / "dinput8_previous.dll").unlink()

    # Case B: single root dinput8_<mod>.dll auto-wires [Proxy] ChainDll and respects explicit opt-out.
    ini_game = fixture_game(root / "Dynamic chain install")
    devreorder = fake_pe(dinput8=True, tag=b"devreorder")
    (ini_game / "dinput8_devreorder.dll").write_bytes(devreorder)
    # Another NHOE proxy named dinput8_nhoe.dll must be ignored by auto-discovery and rejected explicitly.
    (ini_game / "dinput8_nhoe.dll").write_bytes(fake_pe(proxy=True))
    pre_b = installer.json("status", "--game", ini_game)
    assert pre_b["detected_chain_dlls"] == ["dinput8_devreorder.dll"], pre_b
    installer.call("install", "--game", ini_game, "--from-zip", newer, "--chain-dll", "dinput8_nhoe.dll",
                   status=1, contains="another EDUP-NHOE")
    installer.call("install", "--game", ini_game, "--from-zip", newer, "--chain-dll", "../escape.dll",
                   status=1, contains="valid relative")
    installer.call("install", "--game", ini_game, "--from-zip", newer, "--chain-dll", "dinput8.dll",
                   status=1, contains="valid relative")
    installer.call("install", "--game", ini_game, "--from-zip", newer, "--chain-dll", "inputchain/dinput8.dll",
                   status=1, contains="valid relative")
    installer.call("install", "--game", ini_game, "--from-zip", newer, "--chain-dll", "dinput8_mod#1.dll",
                   status=1, contains="valid relative")
    installer.call("install", "--game", ini_game, "--from-zip", newer)
    post_b = installer.json("status", "--game", ini_game)
    assert post_b["proxy"] == "standalone" and post_b["saved_chain_dll"] == "dinput8_devreorder.dll", post_b
    assert "ChainDll=dinput8_devreorder.dll" in (ini_game / "nhoe.ini").read_text()
    assert installer.json("verify", "--game", ini_game) == {"verified": True, "problems": []}

    # Explicit opt-out to none is preserved across subsequent installs.
    installer.call("install", "--game", ini_game, "--from-zip", newer, "--chain-dll", "none")
    assert installer.json("status", "--game", ini_game)["saved_chain_dll"] == "none"
    installer.call("install", "--game", ini_game, "--from-zip", newer)
    assert installer.json("status", "--game", ini_game)["saved_chain_dll"] == "none"

    # Upgrading an older nhoe.ini without [Proxy] auto-appends the single unambiguous candidate.
    (ini_game / "nhoe.ini").write_text("[SCO]\r\nEnabled=0\r\n")
    installer.call("install", "--game", ini_game, "--from-zip", newer)
    ini_text = (ini_game / "nhoe.ini").read_text()
    assert "[SCO]" in ini_text and "[Proxy]" in ini_text and "ChainDll=dinput8_devreorder.dll" in ini_text, ini_text

    # Subfolder inputchain/dinput8_<mod>.dll auto-wiring and multiple-candidate disambiguation.
    (ini_game / "inputchain").mkdir()
    (ini_game / "inputchain/dinput8_specialk.dll").write_bytes(fake_pe(dinput8=True, tag=b"specialk"))
    multi_status = installer.json("status", "--game", ini_game)
    assert multi_status["detected_chain_dlls"] == [
        "dinput8_devreorder.dll", "inputchain/dinput8_specialk.dll"
    ], multi_status
    installer.call("uninstall", "--game", ini_game, "--remove-config")
    if (ini_game / "nhoe.ini").exists():
        (ini_game / "nhoe.ini").unlink()
    # With two candidates, fresh install does not guess.
    installer.call("install", "--game", ini_game, "--from-zip", newer)
    assert installer.json("status", "--game", ini_game)["saved_chain_dll"] == "none"
    # Explicit --chain-dll selects the inputchain/ subfolder DLL and verify validates it.
    installer.call("install", "--game", ini_game, "--from-zip", newer,
                   "--chain-dll", "inputchain/dinput8_specialk.dll")
    assert installer.json("status", "--game", ini_game)["saved_chain_dll"] == "inputchain/dinput8_specialk.dll"
    assert installer.json("verify", "--game", ini_game) == {"verified": True, "problems": []}
    (ini_game / "inputchain/dinput8_specialk.dll").unlink()
    missing_b = installer.json("verify", "--game", ini_game, status=2)
    assert any("inputchain/dinput8_specialk.dll" in p for p in missing_b["problems"]), missing_b
    # Single inputchain/ candidate auto-wires cleanly on fresh install.
    (ini_game / "dinput8_devreorder.dll").unlink()
    (ini_game / "inputchain/dinput8_specialk.dll").write_bytes(fake_pe(dinput8=True, tag=b"specialk"))
    installer.call("uninstall", "--game", ini_game, "--remove-config")
    if (ini_game / "nhoe.ini").exists():
        (ini_game / "nhoe.ini").unlink()
    installer.call("install", "--game", ini_game, "--from-zip", newer)
    assert installer.json("status", "--game", ini_game)["saved_chain_dll"] == "inputchain/dinput8_specialk.dll"
    assert installer.json("verify", "--game", ini_game) == {"verified": True, "problems": []}
    installer.call("uninstall", "--game", ini_game, "--remove-config")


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
