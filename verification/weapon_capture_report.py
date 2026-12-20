#!/usr/bin/env python3
"""Verify the capture report against synthetic timeline and event files."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class WeaponCaptureReport(unittest.TestCase):
    def test_reports_current_motion_links_and_filters_background(self):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            timeline = directory / "timeline.tsv"
            timeline.write_text(
                "epoch_ms\tevent\n1000\tbaseline quiet start\n1100\tready Railgun\n"
                "1200\tfire Railgun\n1250\tstop Railgun\n1300\tready Cannon\n"
                "1350\tfire Cannon\n1450\tmarker removed\n",
                encoding="utf-8",
            )
            capture = directory / "onfoot-events-fixture.jsonl"
            events = [{"type": "onfoot_event_session", "verified_game_sha256": "f" * 64,
                       "time_anchor_qpc": 500, "qpc_frequency": 1000, "capture_start_qpc": 500,
                       "time_anchor_filetime": 116444736010000000}]
            for qpc, event, playing, caller in ((540, 212, 1, None), (700, 212, 1, None),
                                                (705, 252839122, 1, 512), (760, 252839122, 0, None),
                                                (875, 2249258127, 2, None), (950, 5, 3, None)):
                events.append({"type": "onfoot_queue_post", "start_qpc": qpc, "event_id": event,
                               "returned_playing_id": playing, "caller_rva": caller, "game_object_id": 42})
            events.append({"type": "onfoot_event_summary", "capture_closed": True, "capture_end_qpc": 955})
            capture.write_text("".join(json.dumps(event) + "\n" for event in events), encoding="utf-8")
            output = directory / "report.json"
            result = subprocess.run([sys.executable, ROOT / "tools/weapon_capture_report.py", timeline, capture,
                                     "--json", output], check=True, capture_output=True, text=True)
            report = json.loads(output.read_text(encoding="utf-8"))
            self.assertEqual(report["coverage"], {"uncovered_weapons": [], "warnings": []})
            self.assertEqual(report["weapons"], {
                "Railgun": [{"event_id": 252839122, "posts": 2, "played": 1, "first_ms": 5, "objects": 1,
                             "caller_rvas": ["0x200"], "mappings": ["Small fixed railgun (lod1) firing (Motion event 1472761002)"],
                             "shared_with": []}],
                "Cannon": [{"event_id": 2249258127, "posts": 1, "played": 1, "first_ms": 25, "objects": 1,
                            "caller_rvas": [], "mappings": ["Medium fixed cannon (lod1) firing (Motion event 4102759559)"],
                            "shared_with": []}],
            })
            self.assertIn("Medium fixed cannon (lod1) firing (Motion event 4102759559)", result.stdout)

    def test_reports_missing_capture_data_as_partial(self):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            timeline = directory / "timeline.tsv"
            timeline.write_text("epoch_ms\tevent\n1000\tready Railgun\n1100\tfire Railgun\n1200\tmarker removed\n",
                                encoding="utf-8")
            capture = directory / "onfoot-events-aborted.jsonl"
            header = {"type": "onfoot_event_session", "time_anchor_qpc": 500, "qpc_frequency": 1000,
                      "time_anchor_filetime": 116444736010000000, "capture_start_qpc": 500}
            pending = {"type": "onfoot_queue_post", "start_qpc": 550, "end_qpc": 800, "event_id": 212}
            output = directory / "report.json"
            for summary, warning in (
                ('{"type":"onfoot_event_summary",', "The recording has no completion summary."),
                (json.dumps({"type": "onfoot_event_summary", "capture_closed": True,
                             "capture_end_qpc": 900, "time_limit_reached": True}),
                 "The recorder reported a limit, dropped events or an error."),
                (json.dumps({"type": "onfoot_event_summary", "capture_closed": False,
                             "capture_end_qpc": 900}),
                 "The recording has no completion summary."),
            ):
                with self.subTest(warning=warning):
                    capture.write_text("\n".join((json.dumps(header), "", json.dumps(pending), summary, "")), encoding="utf-8")
                    result = subprocess.run([sys.executable, ROOT / "tools/weapon_capture_report.py", timeline, capture,
                                             "--json", output], check=True, capture_output=True, text=True)
                    coverage = json.loads(output.read_text(encoding="utf-8"))["coverage"]
                    self.assertEqual(coverage["uncovered_weapons"], ["Railgun"])
                    self.assertIn(warning, coverage["warnings"])
                    self.assertNotIn("The recording contains malformed lines.", coverage["warnings"])
                    self.assertIn("**Partial capture.**", result.stdout)


if __name__ == "__main__":
    unittest.main()
