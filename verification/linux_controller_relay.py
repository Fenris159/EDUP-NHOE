#!/usr/bin/env python3
"""Exercise the real helper's loopback relay using a simulated SDL gamepad."""

import os
from pathlib import Path
import signal
import socket
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

TOKEN = b"edup-relay-test!"
TARGET = "linux:" + b"4660/22136/serial:relay-fixture".hex()


def reply(sequence, level):
    packet = bytearray(80)
    packet[0:7] = b"EDMH\x01\x02\x01"
    packet[8:24] = TOKEN
    struct.pack_into("<QQ", packet, 24, sequence, 1)
    struct.pack_into("<ffff", packet, 56, level, 0, 0, 0)
    return packet


def exercise(binary, sdl, startup_delay, stall):
    with TemporaryDirectory(dir=Path.cwd()) as scratch, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as game:
        motors = Path(scratch) / "motors"
        game.bind(("127.0.0.1", 0))
        game.setblocking(False)
        environment = dict(os.environ, LD_PRELOAD=sdl, EDUP_TEST_MOTORS=str(motors),
                           SDL_GAMECONTROLLER_IGNORE_DEVICES="0x1234/0x5678",
                           SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT="0x1111/0x1111",
                           SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD="1")
        with subprocess.Popen([binary, "--controller-output", TARGET, str(game.getsockname()[1]), TOKEN.hex()],
                              env=environment) as helper:
            try:
                started = time.monotonic()
                time.sleep(startup_delay)
                stalled = False
                while time.monotonic() - started < 3.1:
                    if stall and not stalled and time.monotonic() - started > .5:
                        time.sleep(stall)
                        stalled = True
                    while True:
                        try:
                            packet, peer = game.recvfrom(128)
                        except BlockingIOError:
                            break
                        if len(packet) == 80 and packet[8:24] == TOKEN and packet[5] == 1:
                            sequence = struct.unpack_from("<Q", packet, 24)[0]
                            game.sendto(reply(sequence, .75 if stalled or startup_delay else .25), peer)
                    assert helper.poll() is None, "the relay exited while its game was responding"
                    time.sleep(.020)

                game.close()
                assert helper.wait(timeout=2) == 0, "game shutdown should stop the helper"
                pulses = motors.read_text().splitlines()
                if stall:
                    assert "2 16383 0" in pulses, "the selected pad did not receive the initial frame"
                    first_pulse = pulses.index("2 16383 0")
                    resumed_pulse = pulses.index("2 49151 0")
                    assert "2 0 0" in pulses[first_pulse + 1:resumed_pulse], (
                        "the selected pad was not stopped during the 140 ms stall before resuming"
                    )
                assert "2 49151 0" in pulses, "the selected pad stayed silent after a delayed reply"
                assert pulses[-1] == "2 0 0", "the selected pad was not stopped during shutdown"
                assert all(pulse.startswith("2 ") for pulse in pulses), "another pad received rumble"
            finally:
                if helper.poll() is None:
                    helper.kill()


def busy(binary, sdl, path):
    """Change the level on every reply, then stop, and return the updates the pad received."""
    with TemporaryDirectory(dir=Path.cwd()) as scratch, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as game:
        motors, updates = Path(scratch) / "motors", Path(scratch) / "updates"
        game.bind(("127.0.0.1", 0))
        game.settimeout(2)
        environment = dict(os.environ, LD_PRELOAD=sdl, EDUP_TEST_MOTORS=str(motors), EDUP_TEST_UPDATES=str(updates))
        environment.pop("EDUP_TEST_PATH", None)
        if path:
            environment["EDUP_TEST_PATH"] = path
        with subprocess.Popen([binary, "--controller-output", TARGET, str(game.getsockname()[1]), TOKEN.hex()],
                              env=environment) as helper:
            try:
                started, replies = time.monotonic(), 0
                while (elapsed := time.monotonic() - started) < 2.3:
                    packet, peer = game.recvfrom(128)
                    if packet[5] != 1:
                        continue
                    replies += elapsed < 2
                    # Small steps are ordinary level changes. Larger rises count as new hits.
                    level = (.40, .45, .50, .45)[replies % 4] if elapsed < 2 else 0
                    game.sendto(reply(struct.unpack_from("<Q", packet, 24)[0], level), peer)
                pulses = motors.read_text().splitlines()
                assert pulses[-1] == "2 0 0", "the pad was still running 300 ms after the last effect"
                assert updates.stat().st_size > replies, "SDL was not serviced often enough to send a held stop"
                return len(pulses), replies
            finally:
                helper.kill()


def terminate(binary, sdl, signum):
    with TemporaryDirectory(dir=Path.cwd()) as scratch, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as game:
        motors = Path(scratch) / "motors"
        game.bind(("127.0.0.1", 0))
        game.settimeout(2)
        environment = dict(os.environ, LD_PRELOAD=sdl, EDUP_TEST_MOTORS=str(motors))
        with subprocess.Popen([binary, "--controller-output", TARGET, str(game.getsockname()[1]), TOKEN.hex()],
                              env=environment) as helper:
            try:
                deadline = time.monotonic() + 3
                while not (motors.exists() and "2 49151 0" in motors.read_text()):
                    assert time.monotonic() < deadline, "the selected pad never received its frame"
                    packet, peer = game.recvfrom(128)
                    if packet[5] == 1:
                        game.sendto(reply(struct.unpack_from("<Q", packet, 24)[0], .75), peer)
                helper.send_signal(signum)
                assert helper.wait(timeout=2) == 0, f"{signum.name} should end the helper cleanly"
                assert motors.read_text().splitlines()[-1] == "2 0 0", f"{signum.name} left the motors running"
            finally:
                if helper.poll() is None:
                    helper.kill()


if __name__ == "__main__":
    exercise(*sys.argv[1:], startup_delay=.35, stall=0)
    exercise(*sys.argv[1:], startup_delay=0, stall=.18)
    sent, replies = busy(*sys.argv[1:], path=None)
    assert 40 < sent <= 2000 // 32 + 4, f"a Bluetooth pad received {sent} updates in two seconds"
    sent, replies = busy(*sys.argv[1:], path="1-2:1.0")
    assert sent >= replies * .9, f"a wired pad received only {sent} of {replies} updates"
    for signum in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        terminate(*sys.argv[1:], signum)
