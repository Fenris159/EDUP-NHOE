#!/usr/bin/env python3
"""Validate the complete three-platform release; optionally publish it."""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import subprocess
import tarfile
import zipfile

from package_preview import MAC_COMPANION_VERSION, ROOT, VERSION
from package_installer import asset_names, checksum

REPOSITORY = "Fenris159/EDUP-NHOE"
XBOX_RULES = "usr/lib/udev/rules.d/74-edup-nhoe-xbox.rules"
RELEASE_PLATFORMS = ("windows-x64", "linux-proton-x64", "macos-crossover-x64")


def expected_members(platform):
    # Keep this contract independent of the assembler and archive manifest.
    common = {"Copy-to-game/dinput8.dll", "Copy-to-game/GameInputRedist.dll",
              "Copy-to-game/GameInputRawInputProxy.exe", "Copy-to-game/nhoe.ini",
              "INSTALL.txt", "manifest.json", "notices/GameInput.txt", "notices/MinHook.txt"}
    if platform == "macos-crossover-x64":
        return common | {"Copy-to-game/ed-vr-haptics.ini", "Copy-to-game/ed-macos-haptics.app/Contents/Info.plist",
                         "Copy-to-game/ed-macos-haptics.app/Contents/MacOS/ed-macos-haptics",
                         "Copy-to-game/ed-macos-haptics.app/Contents/_CodeSignature/CodeResources"}
    vr = {"Existing-chain/dinput8.dll", "notices/OpenVR.txt", "notices/OpenXR.txt"}
    vr |= {"Copy-to-game/ed-vr-haptics/" + name for name in (
        "ed-vr-openxr.dll", "ed-vr-openxr.json", "resources/actions.json",
        "resources/bindings_generic.json", "resources/bindings_knuckles.json",
        "resources/bindings_oculus_touch.json", "resources/bindings_vive_controller.json",
        "resources/haptics.vrmanifest")}
    platform_files = {
        "windows-x64": ("ed-vr-haptics.exe", "openvr_api.dll"),
        "linux-proton-x64": ("ed-vr-haptics", "libed-vr-openxr.so", "libopenvr_api.so", "launch-with-vr.sh"),
    }
    return common | vr | {"Copy-to-game/ed-vr-haptics/" + name for name in platform_files[platform]}


def verify(directory, expected_commit=None, require_clean_source=False):
    assets = []
    manifest_commits = set()
    for platform in RELEASE_PLATFORMS:
        path = directory / f"EDUP-NHOE-{VERSION}-{platform}.zip"
        checksum = path.with_suffix(".zip.sha256")
        expected = hashlib.sha256(path.read_bytes()).hexdigest() + "  " + path.name + "\n"
        if checksum.read_text() != expected:
            raise ValueError(f"Checksum mismatch: {path.name}")
        with zipfile.ZipFile(path) as archive:
            names = archive.namelist()
            if len(names) != len(set(names)) or archive.testzip() is not None:
                raise ValueError(f"Invalid archive: {path.name}")
            if set(names) != expected_members(platform):
                raise ValueError(f"Platform contents mismatch: {path.name}")
            manifest = json.loads(archive.read("manifest.json"))
            if manifest["version"] != VERSION or manifest["platform"] != platform:
                raise ValueError(f"Release identity mismatch: {path.name}")
            source_commit = manifest.get("source_commit")
            if not isinstance(source_commit, str) or not re.fullmatch(r"[0-9a-f]{40}", source_commit):
                raise ValueError(f"Missing or invalid source_commit: {path.name}")
            if expected_commit is not None and source_commit != expected_commit:
                raise ValueError(f"Source commit mismatch ({source_commit} != {expected_commit}): {path.name}")
            if require_clean_source and manifest.get("source_dirty", True):
                raise ValueError(f"Archive built from dirty working tree: {path.name}")
            manifest_commits.add(source_commit)
            members = manifest["supplied_files_sha256"]
            if set(names) != set(members) | {"manifest.json"}:
                raise ValueError(f"Unlisted package files: {path.name}")
            if any(hashlib.sha256(archive.read(name)).hexdigest() != digest for name, digest in members.items()):
                raise ValueError(f"Package member mismatch: {path.name}")
            if platform == "macos-crossover-x64":
                info = plistlib.loads(archive.read("Copy-to-game/ed-macos-haptics.app/Contents/Info.plist"))
                if (info.get("CFBundleVersion") != MAC_COMPANION_VERSION or
                        info.get("CFBundleShortVersionString") != MAC_COMPANION_VERSION):
                    raise ValueError(f"Expected native Mac companion {MAC_COMPANION_VERSION}")
        assets.extend((path, checksum))
    if len(manifest_commits) != 1:
        raise ValueError(f"Mixed source commits across platform archives: {sorted(manifest_commits)}")
    return assets


def verify_installers(directory):
    paths = [directory / name for name in asset_names()]
    windows, appimage, deb, linux, aur = paths
    assets = []
    for path in paths:
        sidecar = path.with_name(path.name + ".sha256")
        if sidecar.read_text() != f"{checksum(path)}  {path.name}\n":
            raise ValueError(f"Invalid installer checksum: {path.name}")
        assets.extend((path, sidecar))
    for path, signature in [(windows, b"MZ"), (appimage, b"\x7fELF"), (deb, b"!<arch>\n")]:
        with path.open("rb") as stream:
            if stream.read(len(signature)) != signature:
                raise ValueError(f"Wrong installer format: {path.name}")
    with tarfile.open(linux, "r:gz") as archive:
        names = [member.name for member in archive.getmembers()]
        if (len(set(names)) != len(names) or
                any(not member.isfile() or ".." in Path(member.name).parts or not member.name.startswith("usr/")
                    for member in archive.getmembers())):
            raise ValueError("Unexpected member in installer tarball")
        with archive.extractfile("usr/share/edup-nhoe/payload.zip") as bundled:
            manual = directory / f"EDUP-NHOE-{VERSION}-linux-proton-x64.zip"
            if hashlib.sha256(bundled.read()).hexdigest() != checksum(manual):
                raise ValueError("Installer tarball contains a different Linux payload")
        if not archive.getmember("usr/bin/edup-nhoe-installer").mode & 0o100:
            raise ValueError("Installer tarball binary is not executable")
        with archive.extractfile(XBOX_RULES) as rules:
            if rules.read() != (ROOT / "packaging/linux" / Path(XBOX_RULES).name).read_bytes():
                raise ValueError("Installer tarball contains different Xbox udev rules")
    if f"./{XBOX_RULES}" not in command("dpkg-deb", "--contents", str(deb)).split():
        raise ValueError("Debian package is missing the Xbox udev rules")
    with tarfile.open(aur, "r:gz") as archive:
        members = archive.getmembers()
        if len(members) != 2 or {member.name for member in members} != {"PKGBUILD", ".SRCINFO"}:
            raise ValueError("Unexpected contents in the AUR recipe")
        for member in members:
            if not member.isfile():
                raise ValueError(f"Invalid AUR recipe file: {member.name}")
            with archive.extractfile(member) as source:
                text = source.read().decode()
                if checksum(linux) not in text or linux.name not in text or f"/v{VERSION}/" not in text:
                    raise ValueError(f"AUR recipe does not pin the release tarball: {member.name}")
    return assets


def command(*arguments):
    return subprocess.check_output(arguments, cwd=ROOT, text=True).strip()


def resolve_notes(notes_file=None, root=ROOT):
    if notes_file is not None:
        return Path(notes_file)
    for name in ("RELEASE.md", "release.md"):
        candidate = Path(root) / name
        if candidate.is_file():
            return candidate
    return Path(root) / "RELEASE.md"


def validate_notes(notes_path, version=VERSION):
    notes_path = Path(notes_path)
    if not notes_path.is_file():
        raise ValueError(f"Release notes file not found: {notes_path}")
    text = notes_path.read_text(encoding="utf-8").strip()
    if not text:
        raise ValueError(f"Release notes file is empty: {notes_path}")
    if version not in text:
        raise ValueError(f"Release notes file {notes_path.name} does not mention version {version}")
    return notes_path


def publish(directory, notes, dry_run=False):
    notes = validate_notes(notes, VERSION)
    if command("git", "status", "--porcelain"):
        raise ValueError("Commit the reviewed source before publishing")
    commit = command("git", "rev-parse", "HEAD")
    assets = verify(directory, expected_commit=commit, require_clean_source=True)
    assets += verify_installers(directory)
    tag = "v" + VERSION
    remote = command("gh", "api", f"repos/{REPOSITORY}/git/ref/heads/main", "--jq", ".object.sha")
    if remote != commit:
        raise ValueError("Push the reviewed commit to public main first")
    if not dry_run:
        if command("git", "rev-parse", tag + "^{commit}") != commit:
            raise ValueError("Release tag must identify the reviewed source commit")
        remote_tag = command("gh", "api", f"repos/{REPOSITORY}/git/ref/tags/{tag}", "--jq", ".object.sha")
        if remote_tag != commit:
            raise ValueError("Push the reviewed commit to public main and its lightweight release tag first")
    pages = json.loads(command("gh", "api", f"repos/{REPOSITORY}/commits/{commit}/check-runs", "--paginate", "--slurp"))
    checks = [check for page in pages for check in page["check_runs"]]
    for name in ("native", "windows", "macos", "installer-linux", "release-packages"):
        matches = [check for check in checks if check["name"] == name]
        latest = max(matches, key=lambda check: check.get("id", 0)) if matches else None
        if not latest or latest.get("status") != "completed" or latest.get("conclusion") != "success":
            raise ValueError(f"Required CI check has not succeeded: {name}")
    for asset in assets:
        subprocess.run(["gh", "attestation", "verify", str(asset), "--repo", REPOSITORY,
                        "--source-ref", "refs/heads/main", "--source-digest", commit,
                        "--signer-workflow", f"{REPOSITORY}/.github/workflows/ci.yml"],
                       cwd=ROOT, check=True)
    if dry_run:
        print(f"PASS dry-run checks, CI status, attestations and notes ({notes.name})", flush=True)
        return
    release_args = ["gh", "release", "create", tag, *map(str, assets), "--repo", REPOSITORY,
                    "--verify-tag", "--title", f"EDUP - NHOE {VERSION}",
                    "--notes-file", str(notes)]
    if "-" in VERSION:
        release_args.append("--prerelease")
    subprocess.run(release_args, cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", type=Path, default=ROOT / "dist")
    parser.add_argument("--with-installers", action="store_true")
    parser.add_argument("--publish", action="store_true")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--notes-file", type=Path)
    args = parser.parse_args()
    if args.publish and args.dry_run:
        parser.error("Use either --publish or --dry-run, not both")
    notes_path = None
    if args.publish or args.dry_run:
        notes_path = resolve_notes(args.notes_file).resolve()
        try:
            validate_notes(notes_path, VERSION)
        except ValueError as error:
            parser.error(str(error))
    verify(args.directory.resolve())
    print("PASS all three packages, member hashes and six release assets", flush=True)
    if args.with_installers or args.publish or args.dry_run:
        verify_installers(args.directory.resolve())
        print("PASS Windows installer, AppImage, Debian package and AUR release assets", flush=True)
    if args.publish or args.dry_run:
        publish(args.directory.resolve(), notes_path, dry_run=args.dry_run)


if __name__ == "__main__":
    main()
