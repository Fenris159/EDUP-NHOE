#!/usr/bin/env python3
"""Build the installer artifacts from the matching manual-copy ZIPs."""

import argparse
import gzip
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import zipfile

from package_preview import ROOT, VERSION, latest_code_commit_timestamp

LINUX = ROOT / "packaging/linux"
DESKTOP = "org.fenris159.edup-nhoe-installer"
APPIMAGE_TOOL = "https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage"
APPIMAGE_TOOL_SHA256 = "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"
APPIMAGE_RUNTIME = "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64"
APPIMAGE_RUNTIME_SHA256 = "2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"
LIBRARY_LINE = re.compile(r"^\s*(\S+)\s*=>\s*(/\S+)\s+\(")
SYSTEM_LIBRARY = re.compile(r"^(lib(c|m|pthread|dl|rt|resolv|util|anl|stdc\+\+|gcc_s)\.so\.|ld-linux)")
NATIVE_INSTALLER = "edup-nhoe-installer"


def asset_names():
    # GitHub rewrites tildes in uploaded filenames. Debian's control version still uses one.
    return (
        f"EDUP-NHOE-Installer-{VERSION}-win64.exe",
        f"EDUP-NHOE-Installer-{VERSION}-x86_64.AppImage",
        f"edup-nhoe-installer_{VERSION.replace('-preview.', '.preview')}_amd64.deb",
        f"EDUP-NHOE-Installer-{VERSION}-linux-x86_64.tar.gz",
        f"EDUP-NHOE-Installer-{VERSION}-aur.tar.gz",
    )


def checksum(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def command(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def manual_archive(directory, platform):
    path = directory / f"EDUP-NHOE-{VERSION}-{platform}.zip"
    expected = f"{checksum(path)}  {path.name}\n"
    if path.with_suffix(".zip.sha256").read_text() != expected:
        raise ValueError("Invalid manual-copy archive checksum")
    return path


def cmake_build(build, package, toolchain=None):
    config = ["cmake", "-S", str(ROOT / "installer"), "-B", str(build), "-G", "Ninja",
              "-DCMAKE_BUILD_TYPE=Release", f"-DINSTALLER_PAYLOAD={package}"]
    if toolchain:
        config.append(f"-DCMAKE_TOOLCHAIN_FILE={toolchain}")
    command(*config)
    command("cmake", "--build", str(build), "--parallel", "2")


def stage_linux(install, build, manual):
    command("cmake", "--install", str(build), "--prefix", str(install / "usr"))
    share = install / "usr/share"
    for subdir, name in [
        ("applications", DESKTOP + ".desktop"),
        ("metainfo", DESKTOP + ".metainfo.xml"),
        ("icons/hicolor/scalable/apps", DESKTOP + ".svg"),
    ]:
        destination = share / subdir
        destination.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(LINUX / name, destination / name)

    notices = share / "edup-nhoe/notices"
    with zipfile.ZipFile(manual) as archive:
        for name in ("GameInput", "MinHook", "OpenVR", "OpenXR"):
            (notices / f"{name}.txt").write_bytes(archive.read(f"notices/{name}.txt"))
    shutil.copyfile(ROOT / "THIRD-PARTY.md", notices / "EDUP-NHOE.txt")
    return install / "usr/bin" / NATIVE_INSTALLER


def build_deb(install, output):
    debian = install / "DEBIAN"
    debian.mkdir()
    (debian / "control").write_text(
        f"Package: edup-nhoe-installer\nVersion: {VERSION.replace('-preview.', '~preview')}\n"
        "Architecture: amd64\nSection: games\nPriority: optional\n"
        "Maintainer: Fenris159 <https://github.com/Fenris159>\n"
        "Depends: libc6 (>= 2.34), libcurl4, libssl3, libsdl2-2.0-0 (>= 2.0.18), libsqlite3-0, libglib2.0-0, libpulse0, ca-certificates\n"
        "Description: Install EDUP-NHOE haptics for Elite Dangerous\n"
        " Manage game files and optional Steam or OpenXR settings in the desktop installer.\n")
    # Debian has no trigger for udev rules, so apply ours to controllers already connected.
    postinst = debian / "postinst"
    postinst.write_text(
        "#!/bin/sh\nset -e\n"
        'if [ "$1" = configure ] && [ -d /run/udev ]; then\n'
        "    udevadm control --reload || true\n"
        "    udevadm trigger --action=change --subsystem-match=hidraw || true\n"
        "fi\n")
    postinst.chmod(0o755)
    doc = install / "usr/share/doc/edup-nhoe-installer"
    doc.mkdir(parents=True, exist_ok=True)
    notices = install / "usr/share/edup-nhoe/notices"
    (doc / "copyright").write_text("\n\n".join(p.read_text(errors="replace") for p in sorted(notices.iterdir())))
    command("dpkg-deb", "--root-owner-group", "--build", str(install), str(output))
    shutil.rmtree(debian)


def tarball(destination, base, paths):
    timestamp = latest_code_commit_timestamp()
    with destination.open("wb") as output, gzip.GzipFile(filename="", fileobj=output, mode="wb",
                                                       mtime=timestamp) as compressed:
        with tarfile.open(fileobj=compressed, mode="w", format=tarfile.PAX_FORMAT) as archive:
            for relative in paths:
                path = base / relative
                info = archive.gettarinfo(str(path), arcname=str(relative))
                info.uid = info.gid = 0
                info.uname = info.gname = ""
                info.mtime = timestamp
                with path.open("rb") as stream:
                    archive.addfile(info, stream)


def add_appimage_libraries(appdir, binary):
    private = appdir / "usr/lib/edup-nhoe"
    private.mkdir(parents=True)
    for line in subprocess.check_output(["ldd", str(binary)], text=True).splitlines():
        if "not found" in line:
            raise ValueError(f"Missing AppImage dependency: {line.strip()}")
        match = LIBRARY_LINE.match(line)
        if not match or SYSTEM_LIBRARY.match(match[1]):
            continue
        path = Path(match[2]).resolve()
        shutil.copyfile(path, private / match[1])
        original = match[2]
        candidates = (original, str(path), str(path).replace("/usr/lib/", "/lib/", 1),
                      str(Path("/usr") / original.lstrip("/")))
        owner = None
        for candidate in dict.fromkeys(candidates):
            package = subprocess.run(["dpkg-query", "-S", candidate], text=True, capture_output=True)
            if package.returncode == 0:
                owner = package.stdout.split(": ", 1)[0].split(":", 1)[0]
                break
        if not owner:
            raise ValueError(f"Cannot identify the package supplying AppImage dependency {match[1]}")
        notices = appdir / "usr/share/edup-nhoe/notices"
        copyright_file = Path("/usr/share/doc") / owner / "copyright"
        shutil.copyfile(copyright_file, notices / f"{owner}.copyright")
        source = subprocess.check_output(["dpkg-query", "-W", "-f=${source:Package} ${source:Version}", owner],
                                         text=True)
        with (notices / "appimage-dependencies.txt").open("a") as inventory:
            inventory.write(f"{match[1]} — {owner} (Ubuntu source {source})\n")


def build_appimage(appdir, binary, output, tool, runtime):
    add_appimage_libraries(appdir, binary)
    shutil.copyfile(LINUX / "AppRun", appdir / "AppRun")
    (appdir / "AppRun").chmod(0o755)
    for suffix in (".desktop", ".svg"):
        shutil.copyfile(LINUX / (DESKTOP + suffix), appdir / (DESKTOP + suffix))
    command("env", "ARCH=x86_64", "APPIMAGE_EXTRACT_AND_RUN=1", str(tool), "--no-appstream",
            "--runtime-file", str(runtime),
            str(appdir), str(output))
    output.chmod(0o755)
    command("env", "APPIMAGE_EXTRACT_AND_RUN=1", str(output), "--help", stdout=subprocess.DEVNULL)


def build_aur(work, native_tarball, output):
    work.mkdir()
    replacements = {
        "@ARCH_VERSION@": VERSION.replace("-preview.", "preview").replace("-", "."),
        "@TARBALL@": native_tarball.name,
        "@SHA256@": checksum(native_tarball),
        "@VERSION@": VERSION,
    }
    for name in ("PKGBUILD", ".SRCINFO"):
        text = (LINUX / (name + ".in")).read_text()
        for source, target in replacements.items():
            text = text.replace(source, target)
        (work / name).write_text(text)
    command("bash", "-n", str(work / "PKGBUILD"))
    tarball(output, work, (Path("PKGBUILD"), Path(".SRCINFO")))


def build(directory, work, tool, runtime):
    windows, appimage, deb, native, aur = (directory / name for name in asset_names())
    win_zip = manual_archive(directory, "windows-x64")
    linux_zip = manual_archive(directory, "linux-proton-x64")

    cmake_build(work / "windows", win_zip, ROOT / "cmake/mingw64.cmake")
    shutil.copyfile(work / "windows/edup-nhoe-installer.exe", windows)
    cmake_build(work / "linux", linux_zip)

    install = work / "AppDir"
    if install.exists():
        shutil.rmtree(install)
    binary = stage_linux(install, work / "linux", linux_zip)
    paths = sorted(path.relative_to(install) for path in install.rglob("*") if path.is_file())
    tarball(native, install, paths)
    build_deb(install, deb)
    build_appimage(install, binary, appimage, tool, runtime)
    aur_work = work / "aur"
    if aur_work.exists():
        shutil.rmtree(aur_work)
    build_aur(aur_work, native, aur)

    for path in (windows, appimage, deb, native, aur):
        path.with_name(path.name + ".sha256").write_text(f"{checksum(path)}  {path.name}\n")


def pinned_download(path, url, expected, executable=False):
    if not path.exists():
        part = path.with_name(path.name + ".part")
        try:
            command("curl", "--fail", "--silent", "--show-error", "--location",
                    "--proto", "=https", "--proto-redir", "=https",
                    "--output", str(part), url)
            if checksum(part) != expected:
                raise ValueError(f"Pinned download changed: {path.name}")
            if executable:
                part.chmod(0o755)
            part.replace(path)
        except Exception:
            part.unlink(missing_ok=True)
            raise
    if checksum(path) != expected:
        raise ValueError(f"Pinned download changed: {path.name}")
    if executable:
        path.chmod(0o755)
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", type=Path, default=ROOT / "dist")
    parser.add_argument("--build", type=Path, default=ROOT / "build/installer-release")
    parser.add_argument("--appimagetool", type=Path)
    parser.add_argument("--appimage-runtime", type=Path)
    options = parser.parse_args()
    work = options.build.resolve()
    work.mkdir(parents=True, exist_ok=True)
    tool = options.appimagetool or pinned_download(work / "appimagetool.AppImage",
                                                   APPIMAGE_TOOL, APPIMAGE_TOOL_SHA256, executable=True)
    runtime = options.appimage_runtime or pinned_download(work / "runtime-x86_64",
                                                          APPIMAGE_RUNTIME, APPIMAGE_RUNTIME_SHA256)
    build(options.directory.resolve(), work, tool.resolve(), runtime.resolve())


if __name__ == "__main__":
    main()
