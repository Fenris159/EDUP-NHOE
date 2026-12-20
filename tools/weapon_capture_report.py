#!/usr/bin/env python3
"""Compare a weapon-fire timeline to an EDUP onfoot-events JSONL recording."""

import argparse
from collections import defaultdict
import csv
import json
from pathlib import Path
import re


ROUTES = Path(__file__).resolve().parents[1] / "include/edtrace/ship_weapon_routes.hpp"
FILETIME_UNIX_EPOCH = 116444736000000000
FILETIME_TICKS_PER_SECOND = 10_000_000
FILETIME_TICKS_PER_MILLISECOND = 10_000


def load_routes():
    known = defaultdict(set)
    text = ROUTES.read_text(encoding="utf-8")
    profiles = re.findall(
        r"\{ShipWeaponFamily::(\w+),\s*ShipWeaponSize::(\w+),\s*\{\{([^{}]+)\},\s*\{([^{}]+)\}\}\}",
        text,
    )
    links = re.findall(
        r"\{(\d+)u?,\s*(\d+)u?,\s*(\d+)u?,\s*ShipWeaponSize::\w+\},\s*//\s*([^\r\n]+)",
        text,
    )
    if not profiles or not links:
        raise ValueError("Could not read both weapon tables in ship_weapon_routes.hpp")
    for family, size, *lods in profiles:
        for lod, cues in enumerate(lods):
            for role, value in zip(("start", "stop", "shot"), cues.split(","), strict=True):
                event = int(value.strip().removesuffix("u"))
                if event:
                    known[event].add(f"{family}/{size} {role} LOD{lod}")
    for firing, native, motion, label in links:
        for value, role in ((firing, "firing"), (native, "native firing"), (motion, "motion")):
            if int(value):
                known[int(value)].add(f"{label.strip()} {role} (Motion event {motion})")
    return known


def load_timeline(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream, delimiter="\t")
        if not {"epoch_ms", "event"}.issubset(reader.fieldnames or []):
            raise ValueError("Timeline needs epoch_ms and event columns")
        marks = [(int(row["epoch_ms"]), row["event"].strip()) for row in reader]
    if any(previous[0] > current[0] for previous, current in zip(marks, marks[1:])):
        raise ValueError("Timeline timestamps must be in order")

    quiet, weapons = [], []
    active = None
    for time, event in marks:
        if event == "baseline quiet start" or event.startswith(("ready ", "fire ")):
            next_window = (time, event[5:] if event.startswith("fire ") else None)
        elif event in ("baseline quiet end", "marker removed"):
            next_window = None
        else:
            # The spoken stop prompt can precede the player's release.
            continue
        if active is not None:
            start, weapon = active
            if weapon is None:
                quiet.append((start, time))
            else:
                weapons.append((start, time, weapon))
        active = next_window
        if event == "marker removed":
            break
    if active is not None or not weapons or not any(end > start for start, end in quiet):
        raise ValueError("Timeline needs a quiet interval and a completed weapon window")
    return quiet, weapons


def epoch_ms(qpc, session):
    offset = (qpc - session["time_anchor_qpc"]) * FILETIME_TICKS_PER_SECOND
    ticks = session["time_anchor_filetime"] - FILETIME_UNIX_EPOCH + offset // session["qpc_frequency"]
    return ticks // FILETIME_TICKS_PER_MILLISECOND


def capture_coverage(session, summary, first, last, quiet, weapons, malformed):
    warnings = []
    if malformed:
        warnings.append("Some recording lines were truncated or invalid.")
    if not summary or not summary.get("capture_closed"):
        warnings.append("The recording has no completion summary.")
    summary = summary or {}
    if any(summary.get(key) for key in (
        "installation_error", "logging_error", "time_limit_reached", "limit_reached",
        "queue_drops", "admission_drops", "storage_drops",
    )):
        warnings.append("The recorder reported a limit, dropped events or an error.")

    begin = session.get("capture_start_qpc") or first
    # A limit can be noticed after recording ceased or after the last stored row.
    # Only an orderly close can attest coverage through the admission cutoff.
    stopped_by_limit = any(summary.get(key) for key in ("time_limit_reached", "limit_reached", "logging_error"))
    orderly_close = bool(summary.get("capture_closed")) and not stopped_by_limit
    finish = (summary.get("capture_end_qpc") or last) if orderly_close else last
    start_ms = epoch_ms(begin, session) if begin is not None else None
    end_ms = epoch_ms(finish, session) if finish is not None else None

    def observed(start, end):
        return start_ms is not None and end_ms is not None and start_ms <= start < end <= end_ms

    uncovered = sorted({weapon for start, end, weapon in weapons if not observed(start, end)})
    if uncovered:
        warnings.append("Some firing windows extend outside the observed recording.")
    if any(start < end and not observed(start, end) for start, end in quiet):
        warnings.append("Some quiet periods extend outside the observed recording.")
    return {"uncovered_weapons": uncovered, "warnings": warnings}


def build_report(timeline, events):
    quiet, weapons = load_timeline(timeline)
    routes = load_routes()
    posts_by_weapon = {weapon: defaultdict(list) for _, _, weapon in weapons}
    background = set()
    session = summary = first = last = None
    malformed = False
    with events.open(encoding="utf-8") as stream:
        for line in stream:
            if not line.strip():
                continue
            try:
                record = json.loads(line)
            except json.JSONDecodeError:
                malformed = True
                continue
            time_in = record.get("start_qpc")
            if isinstance(time_in, int):
                first = time_in if first is None else min(first, time_in)
                # A call can finish after the recorder has stopped admitting posts.
                last = time_in if last is None else max(last, time_in)
            if record["type"] == "onfoot_event_session":
                if session is not None or record["qpc_frequency"] <= 0:
                    raise ValueError("Expected one session header with a positive QPC frequency")
                session = record
            elif record["type"] == "onfoot_event_summary":
                summary = record
            elif record["type"] == "onfoot_queue_post":
                if session is None:
                    raise ValueError("Queue post precedes the recording's session header")
                time = epoch_ms(record["start_qpc"], session)
                event = record["event_id"]
                if any(start <= time < end for start, end in quiet):
                    background.add(event)
                for start, end, weapon in weapons:
                    if start <= time < end:
                        posts_by_weapon[weapon][event].append((time - start, record))
                        break
    if session is None:
        raise ValueError("Recording has no session header")

    coverage = capture_coverage(session, summary, first, last, quiet, weapons, malformed)
    report = {"game_sha256": session.get("verified_game_sha256"), "coverage": coverage, "weapons": {}}
    for weapon, events_by_id in posts_by_weapon.items():
        entries = []
        for event, posts in sorted(events_by_id.items(), key=lambda item: (-len(item[1]), item[0])):
            if event in background:
                continue
            callers = {post["caller_rva"] for _, post in posts if post.get("caller_rva") is not None}
            entries.append({
                "event_id": event,
                "posts": len(posts),
                "played": sum(post["returned_playing_id"] != 0 for _, post in posts),
                "first_ms": min(delay for delay, _ in posts),
                "objects": len({post["game_object_id"] for _, post in posts}),
                "caller_rvas": [hex(caller) for caller in sorted(callers)],
                "mappings": sorted(routes.get(event, ())),
                "shared_with": sorted(other for other, observed in posts_by_weapon.items() if other != weapon and event in observed),
            })
        report["weapons"][weapon] = entries
    return report


def markdown(report):
    lines = ["# Ship weapon capture report", "", f"Game build SHA-256 `{report['game_sha256'] or 'unknown'}`.", "",
             "Listed events occurred during firing windows and were absent from the recorded quiet periods.",
             "Played counts queue posts that returned a playing ID."]
    warnings = report["coverage"]["warnings"]
    if warnings:
        lines.extend(("", "**Partial capture.**", *(f"- {warning}" for warning in warnings)))
    for weapon, entries in report["weapons"].items():
        lines.extend(("", f"## {weapon}", ""))
        if weapon in report["coverage"]["uncovered_weapons"]:
            lines.extend(("Some firing time for this weapon falls outside the recording.", ""))
        if not entries:
            lines.append("No weapon-specific events in the usable records." if warnings else "No weapon-specific events found.")
            continue
        lines.extend(("| Event ID | Posts | Played | First at | Objects | Callers | Mod mappings | Shared with |",
                      "| ---: | ---: | ---: | ---: | ---: | --- | --- | --- |"))
        for entry in entries:
            cols = (str(entry["event_id"]), str(entry["posts"]), str(entry["played"]), f"+{entry['first_ms']} ms",
                    str(entry["objects"]), ", ".join(entry["caller_rvas"]),
                    ", ".join(entry["mappings"]) or "Unmapped", ", ".join(entry["shared_with"]))
            lines.append("| " + " | ".join(col.replace("|", "\\|") for col in cols) + " |")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("timeline", type=Path, help="timeline TSV or directory containing timeline.tsv")
    parser.add_argument("events", type=Path, help="onfoot-events JSONL capture")
    parser.add_argument("--json", type=Path, help="also write a machine-readable report")
    args = parser.parse_args()
    timeline = args.timeline / "timeline.tsv" if args.timeline.is_dir() else args.timeline
    try:
        report = build_report(timeline, args.events)
        if args.json:
            if args.json.resolve() in (timeline.resolve(), args.events.resolve()):
                raise ValueError("Choose a separate path for the JSON report")
            args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    except (OSError, AttributeError, KeyError, TypeError, ValueError) as error:
        parser.error(str(error))
    print(markdown(report))


if __name__ == "__main__":
    main()
