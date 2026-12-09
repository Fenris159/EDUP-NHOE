# Testing and feedback guide

Test one action at a time and report what you physically felt. Distinguish accepted API submissions from actual motor output.

## What to include in a report

- Package version and operating system (plus Proton version on Linux).
- Controller model, connection type (USB, Bluetooth, or wireless dongle), and Steam Input state.
- Active VR frontend and runtime, if used.
- Which grip motors, trigger motors, or VR hands vibrated.

**Mac / CrossOver reports:** Also include your Mac CPU, CrossOver version, bottle engine (Rosetta or ARM64EC/FEX), `[Controller] Output` mode, and both `restoration-status.json` and `macos-haptics-status.json` from the newest session. The Mac package is gamepad-only, and its native four-motor bridge still needs physical confirmation:

- Open `ed-macos-haptics.app` manually first for a no-vibration capability check.
- Test each trigger separately while CrossOver has focus, and confirm fallback returns if the companion is unavailable.
- Connecting multiple controllers intentionally disables automatic native selection.

## Step-by-step gameplay checklist

1. **Native baseline:** Trigger a familiar authored ship cue, such as docking or undocking.
2. **On-foot movement:** Walk, normal jog, and sprint separately on both a station concourse and a planet surface. Walking and normal jogging should stay completely silent; only engaging sprint should trigger mapped footsteps.
3. **On-foot weapon:** Fire a short burst, release, then reload. Note the weapon type and whether vibration stopped cleanly on release.
4. **Jetpack:** Test a short boost, native cutoff, and landing separately.
5. **Scorpion SRV:** Fire the turret and launch missiles separately, noting grip motors versus triggers or VR hands.
6. **Focus, comfort limiter, and native-only mode:** Alt-tab out and back in, then test with added effects disabled. Background output should stop, and disabling additions should keep native authored vibration working. To verify raw unmodified Frontier strength without peak/sustain comfort limiting, toggle `[Comfort] ApplyToNative=0` (or `Enabled=0`) live in `nhoe.ini`.
7. **Supercruise Overdrive (SCO):** In an SCO-capable ship already in supercruise, engage SCO, wait, and disengage. Expect an uneven 2.5-second surge (plus dynamic turbulence as interference builds) and a smooth 2.5-second slowdown on disengage. Confirm both work independently of `[OnFoot]`, and that normal jumps, manual drops, and regaining focus add no SCO cue. SCO reads the native `SCOBoost` switch and `Supercruise_SCOInterference` RTPC directly without polling `Status.json`.
8. **Ship beam lasers:** Fire a short burst in combat and release while holding the ship steady. Report the beam size and whether vibration stopped with the beam or bled into the audio tail.
9. **Trigger strength and Mac reconnect:** Fire a synthesized pulse laser with `[ShipCombat.Weapons] TriggerStrength=100`, then `0`, in `nhoe.ini`. Grip motors should pulse at both values. On Mac, disconnect and reconnect the controller and verify that the companion resumes or fallback stays usable.

## Controller and VR checks

- **New controllers or connections:** Test each grip and trigger separately. On a two-motor route, a trigger-only cue should pulse the matching idle grip at half strength. Repeat after reconnecting and, if possible, with a second controller attached. On Steam, note whether Steam Input was enabled and what controller name Steam showed. A capability mask shows only what the backend advertised—report what you actually felt.
- **VR frontends:** Note whether vibration fired per hand or separately on a trigger. SteamVR and legacy Meta blend trigger cues into the matching hand. OpenXR trigger separation requires the game's negotiated Touch Pro profile and bound trigger endpoints.

## Diagnostics and logs

Each launch creates a timestamped session folder (`YYYY-MM-DD_HH-MM-SS_pid<PID>`, local time) and keeps the current session plus the four newest inactive sessions under `%TEMP%\EDRumbleRestoration` (inside Elite's Proton or CrossOver prefix on Linux/Mac).

- **`restoration-status.json`:** The `build` field identifies the running proxy. On Mac, it also tracks `macos_trigger_frames` and `macos_relaunches`.
- **`controller-routing.log`:** Attach this file for controller routing issues. It records GameInput pads, XInput slots, motor capability masks (`3` = both grips, `7` or `11` = grips + one trigger, `15` = all four motors), selected output, HID errors, and `hid_physical_product` for verified Bluetooth endpoints. Connection numbers stay local to the session, and the log omits input activity, Bluetooth addresses, and serial numbers.

## Noise floor, ship impacts, and relinked weapons

- **Noise floor and docked guards:** Frontier's `<= 0.05` PC converter noise floor stays intact so distant ambient or exterior NPC traffic remains quiet while docked (for example, on an open Fleet Carrier pad). Supplemental world cues also reject emitters marked `attachedToPlayer == 0` and mute unattached exterior events while docked (`dock_status = docked` or `player_location = inside_docking_bay*`).
- **Native and synthesized ship impacts:** Native hull, cockpit, collision, and friction cues run through the restored Motion path. Diagnostic metadata tracks 27 outer events and 17 main-motor sources, including sustained stops (three Corvette-specific associations keep an unresolved gameplay role). Incoming player ship shield impacts (`ShipShield_s_Impact`, `ShipShield_bs_Impact`/`_es_`, `ShipShield_bs_Impact_multibeam`/`_es_`) synthesize live under `[ShipCombat.DefensesAndUtilities] ShieldImpacts` while excluding `_i`/`_o` and collision/friction variants.
- **22 relinked ship weapons:** Test the 22 reconnected audio-only Cannon, Railgun, and Guardian Gauss/Shard Cannon variants one shot at a time with `[ShipCombat]` enabled and `Strength > 0`. These variants call their authored Motion at native gain scaled by `spaceship_size_self`. Charging a railgun and nearby impacts must leave the counters unchanged. Check `ship_motion_posts` and `ship_motion_rejected` in `restoration-status.json`, and verify delivery on hardware.
- **Optional bounded support recorder:** When enabled explicitly for a support test, queue records tag known native routes and retain selected `shield_strength_self`, `hull_strength_self`, `collision_velocity`, and `friction_velocity` values for timing analysis. A recorded route does not prove its nested source played or belonged to your ship (`ownership` stays `unknown`). Self-strength scales still need live confirmation; never substitute targeted-ship journal shield values for your own shields. Each manual window stops after ten minutes, consumes its trigger marker before opening so a leftover file cannot restart on relaunch, and cancels immediately if you delete the marker.
- **Known preview gaps:** Surface coverage, live confirmation of sprint-only footstep gating across concourses and planets, broader tool and combat tuning, and physical validation across VR frontends remain in progress. Report any missing cue with the exact action and context.

## Identify weapon events in a capture

During a support recording, create a tab-separated `timeline.tsv` with `epoch_ms` (Unix milliseconds) and `event` columns. Record `baseline quiet start`, `ready <weapon>`, `fire <weapon>`, and `marker removed`, repeating `ready` and `fire` for each weapon. Each `ready` span counts as quiet, and each `fire` window runs until the next `ready` mark or `marker removed`.

Run the report script with Python 3.10 or later:

```bash
python3 tools/weapon_capture_report.py timeline.tsv onfoot-events-123.jsonl --json report.json
```

The script lists queue posts absent from quiet periods, shows each event's synthesized or native Motion mapping, and flags partial logs or uncovered windows. A returned playing ID proves only queue acceptance; always confirm physical output on your controller or headset.
