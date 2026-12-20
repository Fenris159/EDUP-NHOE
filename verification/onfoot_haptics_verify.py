#!/usr/bin/env python3
"""Run the pure policy and detect deliberately broken copied implementations."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = ["src/onfoot_haptics.cpp", "include/edtrace/onfoot_haptics.hpp", "include/edtrace/onfoot_profiles.hpp",
         "include/edtrace/bindings_triggers.hpp", "include/edtrace/odyssey_haptics_catalog.hpp",
         "include/edtrace/spatial_cache.hpp", "include/edtrace/haptic_frame.hpp",
         "verification/onfoot_haptics.cpp", "verification/onfoot_haptics_verify.py"]


def main():
    original = (ROOT / FILES[0]).read_text()
    hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in FILES}
    results = []
    with tempfile.TemporaryDirectory(prefix="ed-onfoot-policy-") as temporary:
        folder = Path(temporary)

        def run(name, source):
            copied = folder / (name + ".cpp")
            copied.write_text(source)
            exe = folder / name
            built = subprocess.run(["g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                "-I" + str(ROOT / "include"), str(ROOT / "verification/onfoot_haptics.cpp"), str(copied), "-o", str(exe)], capture_output=True, text=True, timeout=60)
            assert built.returncode == 0, built.stderr
            result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
            return {"name": name, "returncode": result.returncode, "stdout": result.stdout, "stderr": result.stderr}

        baseline = run("baseline", original)
        assert baseline["returncode"] == 0, baseline
        mutants = {
            "sprint_gate_bypassed": ("if (!actor->locomotion_known || !IsSprintLocomotion(actor->locomotion)) {\n        ++stats_.rejected;\n        return;\n      }", "(void)IsSprintLocomotion(actor->locomotion); if (!actor->locomotion_known) return;"),
            "death_preserves_pulses": ("if (entering_death) pulses_ = {};", "/* copied fault: leave old pulses on death */"),
            "non_sprint_locomotion_enabled": ("std::fabs(locomotion - kSprintLocomotion) <= kSprintLocomotionTolerance;", "locomotion > (kSprintLocomotion * 0.5f) && kSprintLocomotionTolerance > 0.0f;"),
            "sprint_disabled": ("std::fabs(locomotion - kSprintLocomotion) <= kSprintLocomotionTolerance;", "std::fabs(locomotion - kSprintLocomotion) < -kSprintLocomotionTolerance;"),
            "gait_survives_focus_loss": ("for (auto& actor : actors_) actor.locomotion_known = false;", "/* copied fault: retain old gait */"),
            "inactive_gait_enabled": ("actor->locomotion_known = active_ &&", "actor->locomotion_known ="),
            "vehicle_requires_inside": ("!actor->attached || !actor->vehicle_view", "!actor->attached || !actor->inside || !actor->vehicle_view"),
            "vehicle_ignores_attachment": ("!actor->attached || !actor->vehicle_view", "!actor->vehicle_view"),
            "missile_on_projectile": ("input.id == 313889439", "input.id == 1591166666"),
            "jetpack_wrong_start": ("input.id == 3666194424", "input.id == 3666194425"),
            "jetpack_ignores_cutoff": ("StopJetpack(input.object,now);", "/* copied fault: missing jetpack cutoff */"),
            "jetpack_extends_watchdog": ("!value.stopping && now < value.deadline", "false"),
            "ignore_unattached": ("!active_ || !actor->attached || !actor->inside", "!active_ || !actor->inside"),
            "invent_first_person": ("if (!actor->first) { ++stats_.rejected; return; }", "if (false) { ++stats_.rejected; return; }"),
            "accept_failed_post": ("|| !input.playing ||", "|| false ||"),
            "ignore_release": ("if (!route.start) { StopHold(input.object);", "if (!route.start) {"),
            "ignore_watchdog": ("hold.object && now >= hold.deadline", "false"),
            "ignore_unregistration": ("if (input.result == 1 && actor) { ClearOwner(input.object); *actor = {}; }", "if (input.result == 1 && actor) { *actor = {}; }"),
            "duplicate_landing": ("if (Cue(now, group))", "if ((Cue(now, group), true))"),
            "unknown_gait_enabled": ("if (!actor->locomotion_known || !IsSprintLocomotion(actor->locomotion)) {\n        ++stats_.rejected;\n        return;\n      }", "if (actor->locomotion_known && !IsSprintLocomotion(actor->locomotion)) {\n        ++stats_.rejected;\n        return;\n      }"),
            "turbolift_ignores_location": ("location_state_ == odyssey::kStHangar);", "true);"),
            "ebreach_ignores_proximity": ("effective_dist > 5.0f", "effective_dist > 500.0f"),
            "spatial_ignores_missing_distance": (": (local_self ? 0.0f : -1.0f);", ": (local_self ? 0.0f : 0.0f);"),
            "spatial_ignores_explicit_unattached": ("const bool explicitly_non_player = actor && actor->attached_known && !actor->attached;", "const bool explicitly_non_player = false;"),
            "spatial_ignores_docked_ship": ("const bool docked_in_ship = PlayerDockedInShip();", "const bool docked_in_ship = false;"),
            "global_rtpc_dropped": ("HandleGlobalParameter(input, effects_permitted);", "/* copied fault: drop UINT64_MAX RTPC */"),
            "fp_hud_blocked_without_attached": ("const bool fp_or_hud = actor && actor->inside && !explicitly_non_player;", "const bool fp_or_hud = actor && actor->attached && actor->inside;"),
            "health_switch_ignored": ("if (input.state == odyssey::kSwHealthLow) {", "if (false) {"),
            "caustic_nodamage_ignored": ("if (input.state == odyssey::kSwCausticNoDamage) {", "if (false) {"),
            "plateau_without_attack_ignored": ("if ((pulse.attack || pulse.plateau) && pulse.attack + pulse.plateau < duration)", "if (pulse.attack && pulse.attack + pulse.plateau < duration)"),
            "srv_break_shield_not_excluded": ("if (odyssey::IsExcludedNativeMotionEvent(input.id)) {", "if (false) {"),
            "limpet_deliver_ignores_npc_ship": ("if (!input.playing || !active_ || !cockpit_local || docked_in_ship) { ++stats_.rejected; return true; }", "if (!input.playing || !active_ || (!cockpit_local && false) || docked_in_ship) { ++stats_.rejected; return true; }"),
            "ship_cargo_size_scaling_ignored": ("return ClampRange(std::pow(36.0f / hull, exponent), min_gain, max_gain);", "return (hull + exponent + min_gain + max_gain) > 0.0f ? 1.0f : 1.0f;"),
            "ship_shield_strength_scaling_ignored": ("const float shield_gain = shield_known ? (0.85f + 0.35f * (1.0f - ClampUnit(shield_strength))) : 1.0f;", "const float shield_gain = (shield_known && shield_strength >= 0.0f) ? 1.0f : 1.0f;"),
            "ship_shield_beam_stops_all_attackers": ("StopLoop(input.object, LoopKind::ShipShieldBeam, now, 60);", "StopLoopByKind(LoopKind::ShipShieldMultiBeam, now, 60); StopLoop(input.object, LoopKind::ShipShieldBeam, now, 60);"),
            "scarab_turret_ignores_attachment": ("!actor->attached || actor->first || PlayerDockedInShip()", "actor->first || PlayerDockedInShip()"),
            "srv_thruster_ignores_deadband": ("if (!std::isfinite(value) || value < 10.0f) return 0.0f;", "if (!std::isfinite(value) || value < 0.0f) return 0.0f;"),
            "rhino_rig_ignores_proximity": ("if (input.distance > 30.0f) return 0.0f;", "if (input.distance > 3000.0f) return 0.0f;"),
            "srv_cargo_scoop_ignores_docked": ("case odyssey::kEvSrvCargoScoopDeployed:\n      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship)", "case odyssey::kEvSrvCargoScoopDeployed:\n      if (!input.playing || !active_ || explicitly_non_player)"),
            "turbolift_stop_ignores_distance": ("if (!StopLoop(input.object, LoopKind::Turbolift, now, 280)) {\n      if (effective_dist < 0.0f || effective_dist > 8.0f) { ++stats_.rejected; return true; }", "if (!StopLoop(input.object, LoopKind::Turbolift, now, 280)) {\n      if (false) { ++stats_.rejected; return true; }"),
            "docking_leaves_shield_beam_active": ("if (PlayerDockedInShip()) ClearDockedLoops(input.milliseconds);", "/* copied fault: keep loops active on docking */"),
            "rhino_distant_stop_cancels_local_rig": ("const bool stopped_owner = StopLoop(input.object, LoopKind::MiningRigMechanism, now, 80);\n      if (!stopped_owner && gain > 0.005f) StopLoopByKind(LoopKind::MiningRigMechanism, now, 80);", "const bool stopped_owner = StopLoop(input.object, LoopKind::MiningRigMechanism, now, 80);\n      StopLoopByKind(LoopKind::MiningRigMechanism, now, 80);"),
            "hard_landing_blocked_by_normal_landing": ("group = 52; aspect = Aspect::HardLandings;", "group = 2; aspect = Aspect::HardLandings;"),
            "srv_grounded_attitude_leaks_update": ("const bool grounded = srv_wheels_on_ground_known_ && srv_wheels_on_ground_ > 0.5f;", "const bool grounded = false;"),
            "srv_grounded_attitude_leaks_sample": ("const bool sample_grounded = srv_wheels_on_ground_known_ && srv_wheels_on_ground_ > 0.5f;", "const bool sample_grounded = false;"),
            "srv_wheels_extend_watchdog": ("for (const auto& value : loops_) {\n      if (value.kind == LoopKind::SrvThrusters && !value.stopping && now < value.deadline) return;", "for (auto& value : loops_) {\n      if (value.kind == LoopKind::SrvThrusters && !value.stopping && now < value.deadline) { value.deadline = now + 1200; return; }"),
            "scorpion_wheels_stow_ignores_orbital_bay": ("case odyssey::kEvScorpionWheelsLeftStowStart:\n      if (!input.playing || !active_ || explicitly_non_player || docked_in_orbital_bay)", "case odyssey::kEvScorpionWheelsLeftStowStart:\n      if (!input.playing || !active_ || explicitly_non_player)"),
            "scorpion_wheels_stow_blocks_planetary_pad": ("const bool docked_in_orbital_bay = PlayerDockedInOrbitalBay();", "const bool docked_in_orbital_bay = PlayerDockedInShip();"),
            "scorpion_empty_stop_kills_lock": ("case odyssey::kEvScorpionWheelsLeftStowStop:\n    case odyssey::kEvScorpionWheelsLeftDeployStop:\n    case odyssey::kEvScorpionOriginStowStop:\n    case odyssey::kEvScorpionOriginDeployStop:\n      // 0-action Wwise markers in Scorpion_Int_CockpitEngines: accept cleanly without cutting off\n      // the finite fold/unfold lock clunks or delayed bay deploy touchdown settle.\n      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }\n      ++stats_.accepted;\n      return true;", "case odyssey::kEvScorpionWheelsLeftStowStop:\n    case odyssey::kEvScorpionWheelsLeftDeployStop:\n    case odyssey::kEvScorpionOriginStowStop:\n    case odyssey::kEvScorpionOriginDeployStop:\n      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }\n      StopLoopByKind(LoopKind::ScorpionWheelsStow, now, 90);\n      StopLoopByKind(LoopKind::ScorpionBayLift, now, 90);\n      ++stats_.accepted;\n      return true;"),
            "trigger_handedness_pulse_swap_bypassed": ("trigger_routing_.Swaps(pulse.trigger_slot)", "false"),
            "trigger_handedness_hold_swap_bypassed": ("trigger_routing_.Swaps(hold.trigger_slot)", "false"),
            "trigger_handedness_loop_swap_bypassed": ("trigger_routing_.Swaps(LoopTriggerSlot(loop.kind))", "false"),
            "manifest_scan_ignores_docked": ("case odyssey::kEvManifestScanLoop:\n      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship)", "case odyssey::kEvManifestScanLoop:\n      if (!input.playing || !active_ || explicitly_non_player)"),
            "manifest_scan_out_of_range_ignored": ("if (manifest_scan_out_of_range_) {", "if (false) {"),
            "analyser_no_target_rumbles": ("if (actor->analyser_analysis_in_progress || actor->analyser_steal_in_progress ||\n          actor->analyser_progress > 0.001f) {", "if (true) {"),
            "oxygen_recharge_keeps_low_o2_heartbeat": ("case odyssey::kEvOxygenRechargingStart:\n      // Passive suit oxygen refill after restoring energy/pressurizing stays silent;\n      // also clear any active low-oxygen heartbeat once oxygen is actively refilling.\n      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }\n      vital_low_oxygen_ = false;\n      SyncVitalsHeartbeat(input.object, now, true);", "case odyssey::kEvOxygenRechargingStart:\n      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }"),
            "manifest_scan_zero_inrange_renews": ("if (manifest_scan_progress_ > 0.0f || (manifest_scan_out_of_range_ && input.value >= 0.0f))", "if (input.value >= 0.0f)"),
            "health_level_keeps_alarm_latched": ("else if (actor->health_level >= 0.30f) { vital_low_health_ = false; vital_health_alarm_ = false; }", "else if (actor->health_level >= 0.30f) { vital_low_health_ = false; }"),
            "docking_leaves_caustic_active": ("void OnFootHaptics::ClearDockedLoops(std::uint64_t now) noexcept {\n  StopLoopByKind(LoopKind::CausticBurn, now, 100);", "void OnFootHaptics::ClearDockedLoops(std::uint64_t now) noexcept {\n  /* copied fault: keep caustic active on dock */"),
            "stoploop_clips_at_watchdog": ("value.deadline = std::max(value.deadline, Deadline(now, fade_ms));", "/* copied fault: leave old watchdog deadline */"),
            "hyperdrive_jump_ignores_playing_guard": ("if (input.id == odyssey::kEvHyperdriveJump || input.id == odyssey::kEvSupercruiseManualExit) {\n    if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }", "if (input.id == odyssey::kEvHyperdriveJump || input.id == odyssey::kEvSupercruiseManualExit) {"),
        }
        for name, (old, new) in mutants.items():
            assert old in original, name
            result = run(name, original.replace(old, new))
            assert result["returncode"] != 0 and "FAIL " in result["stderr"], result
            results.append(result)
            print(name, "detected", flush=True)
    assert hashes == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in FILES}
    report = {"passed": True, "scope": "Pure policy only: no game, operating-system controller API or hardware output.",
              "source_sha256": hashes, "baseline": baseline, "mutations": results}
    (ROOT / "build").mkdir(parents=True, exist_ok=True)
    (ROOT / "build/onfoot-haptics-verification.json").write_text(json.dumps(report, indent=2) + "\n")
    print(baseline["stdout"].strip())


if __name__ == "__main__":
    main()
