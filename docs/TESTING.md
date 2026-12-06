# Preview feedback

Report the package version, operating system, Proton version if applicable, controller model, USB/Bluetooth/wireless connection, Steam Input state, and VR frontend/runtime if used. For Mac, include CPU, CrossOver version, bottle engine (Rosetta or ARM64EC/FEX), selected Controller Output mode, restoration-status.json and macos-haptics-status.json from the newest session. The native four-motor route needs physical testing; its package is gamepad only. Open the native app manually for a capability check that sends no vibration. Test each trigger separately while CrossOver has focus and check that fallback returns if the companion is unavailable. Multiple visible controllers deliberately prevent automatic native selection.

Test one action at a time and report what you felt:

1. Original ship feedback during a familiar authored event, such as docking or undocking.
2. Walking, running and sprinting separately on the same surface. Walking should be quiet; running/sprinting should retain mapped contacts.
3. A short weapon burst and release, then a reload. Include weapon type and whether the feedback stopped.
4. A short jetpack boost, native cutoff and landing separately.
5. Scorpion turret fire and missile launch separately, noting main motors versus triggers or hands.
6. Focus loss/regain and disabling added effects. Background output should stop, and disabling additions should preserve any active original authored effect.
7. In a SCO-capable ship already in supercruise, engage SCO, wait, then disengage. Check for a rough shake that settles over 2.5 seconds (plus dynamic turbulence if SCO interference builds) and a smooth slowdown of the same length on disengage. Verify both effects are independent of the Odyssey setting. Ordinary jumps, manual supercruise exits, and regaining focus during SCO should add no SCO effect. SCO hooks the game's native `SCOBoost` switch and `Supercruise_SCOInterference` RTPC directly without reading `Status.json`.
8. Fire a short beam burst in combat, then release while the ship is otherwise steady. Report the beam size and whether vibration stops with the beam or continues into the audio tail.
9. Compare both trigger actuators on a synthesized pulse laser shot at `[ShipCombat.Weapons] TriggerStrength=100` and `0` in `nhoe.ini`. The grip motors should pulse at both values. On Mac, disconnect and reconnect the controller and confirm the companion resumes output or the fallback remains usable.

For VR, identify whether the output was per hand or separately localized at a trigger. Stock SteamVR and legacy Meta output blend trigger contributions into the corresponding hand. OpenXR trigger separation requires the application's negotiated profile and bound endpoints.

The `build` field in `restoration-status.json` identifies the running proxy. Mac status also records `macos_trigger_frames` and `macos_relaunches` for the current session.

For controller routing problems, attach `controller-routing.log` from the newest session under `%TEMP%\EDRumbleRestoration`. It records changes to detected GameInput pads, XInput slots, motor capability masks, the chosen output, and HID errors. `motor_mask=3` means both grip motors, `7` or `11` adds one trigger, and `15` includes both. `hid_physical_product` records the product code of the verified Bluetooth endpoint. Connection numbers are local to the session. The log omits input activity, Bluetooth addresses, and serial numbers.

For a new controller or connection, check each grip and trigger separately. On a two-motor route, a trigger-only cue should pulse its corresponding grip. Repeat after reconnecting and, if possible, with a second pad connected. On Steam, report whether Steam Input was enabled and what controller Steam displayed. The capability mask records what the backend exposed. Report which motors you actually felt.

Frontier's native `<= 0.05` PC converter noise floor is preserved so faint sub-cutoff distant ambient/exterior NPC ship bleed stays quiet (for example while docked on an open Fleet Carrier deck). Supplemental world/proximity cues also reject emitters explicitly marked `attachedToPlayer == 0` and mute unattached exterior cues while docked in a ship (`dock_status = docked` or `player_location = inside_docking_bay*`).

Known preview gaps include surface coverage, the inferred walk/run threshold, broader tool/combat mapping, and physical validation across VR frontends. A missing effect should be reported with its exact action and context.

Native ship impact, collision and friction effects use the shared restored Motion output when the game dispatches them. The diagnostic mapping covers 27 native outer events and 17 existing main-motor sources, including authored sustained-impact and friction stops. Three Corvette-specific associations retain an unresolved gameplay role. Self-scoped incoming player ship shield impacts (`ShipShield_s_Impact`, `ShipShield_bs_Impact`/`_es_`, and `ShipShield_bs_Impact_multibeam`/`_es_`) are synthesized live under `[ShipCombat.DefensesAndUtilities] ShieldImpacts` while excluding non-self `_i`/`_o` and collision/friction variants.

When a support test explicitly enables the optional bounded recorder, its queue records now identify these known native routes and their play/stop source associations. They also retain selected `shield_strength_self`, `hull_strength_self`, `collision_velocity` and `friction_velocity` requests for timing comparisons. A recorded route is not proof that its nested source executed or that the affected ship was yours; ownership remains `unknown`. The self-strength parameter scale still needs live verification, and targeted-ship journal shield values must not be used as your own shield readings.

Each manually started observation stops within ten minutes and must end before the next test is started. The recorder consumes the request before recording so a leftover marker cannot reopen it on relaunch. Removing the marker cancels the current observation. The time limit applies to each observation window.

For the 22 reconnected audio-only Cannon, Railgun, and Guardian Gauss/Shard Cannon variants, test one discharge at a
time with `[ShipCombat]` enabled and a nonzero strength. These audio-only
firing variants call their matching authored Motion at native gain
(scaled by `spaceship_size_self`). Charging a railgun and nearby impacts should leave the linked
firing counters unchanged. The session status counts accepted and failed Motion posts in
`ship_motion_posts` and `ship_motion_rejected`. Feel the effect on hardware
to confirm delivery.

## Identify weapon events in a capture

During a support recording, save a tab-separated `timeline.tsv` with `epoch_ms` and `event` columns. Use Unix milliseconds for each mark. Record `baseline quiet start`, `ready <weapon>`, `fire <weapon>`, and `marker removed`. Repeat the ready and fire marks for each weapon. The ready period counts as quiet, and the firing window ends at the next ready mark or at marker removal.

Run the report with Python 3.10 or later. It lists queue posts absent from the recorded quiet periods and shows each event's current synthesized or native Motion mapping. The report flags partial recordings and uncovered windows. A returned playing ID records queue acceptance. Physical output still needs a controller or headset check.

```bash
python3 tools/weapon_capture_report.py timeline.tsv onfoot-events-123.jsonl --json report.json
```
