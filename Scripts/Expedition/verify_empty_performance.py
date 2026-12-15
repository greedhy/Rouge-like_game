"""Capture three 1080p empty-room samples from one real expedition in freshly launched games."""

import argparse
import json
import re
import sys
import time
from pathlib import Path

from performance_trace import configure_capture, read_capture


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Scripts/Rooms"))
from verify_expedition_resume import ResumeProbe, is_camp_menu


def capture_empty(probe, index, previous_entry):
    name = f"empty{index}"
    probe.start(name, performance=True)
    if previous_entry is None:
        probe.command("create_character", "PerformanceQA", probe.profession)
        probe.wait("new character opens camp", is_camp_menu)
        probe.command("click", "SinglePlayerButton")
    else:
        probe.command("open_character")
        probe.wait("existing character opens camp", is_camp_menu)
        probe.command("click", "ExpeditionRecordButton")
        probe.command("click", "ResumeExpedition")
    entry = probe.ready(name)
    identity = ("seed", "generation_digest", "safe_room", "character")
    if previous_entry and any(entry[key] != previous_entry[key] for key in identity):
        raise RuntimeError("The empty baseline resumed on a different expedition layout or entrance")

    settings = configure_capture(probe)
    time.sleep(8)  # Warm up after quality changes and asset streaming.
    probe.command("perf_capture")
    measured = probe.wait("Unreal wrote the raw CSV capture",
                          lambda state: state.get("perf_csv") or state.get("perf_error"))
    if measured.get("current_room") != entry["safe_room"] or not measured.get("run_exploring"):
        raise RuntimeError("The player left the empty entrance during capture")

    reading = {"scene": "empty", "repeat": index, "settings": settings, **read_capture(probe, measured)}
    probe.command("run_click", "AskToLeaveExpedition")
    probe.command("run_click", "ConfirmLeaveExpedition")
    probe.wait("save and return to camp", is_camp_menu)
    probe.stop(through_camp=True)
    return entry, reading


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path, required=True)
    parser.add_argument("--repeats", type=int, choices=(1, 2, 3), default=3)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    game = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    probe = ResumeProbe(folder, args.run, game, "d3d12", 100, "Stander")
    probe.viewport_size = (1920, 1080)
    report = {
        "executable": str(game), "rhi": probe.rhi, "runs": [], "passed": False,
        "scope": "Local diagnostic, rendered offscreen at the expedition entrance. Includes the development probe.",
    }
    entry = None
    try:
        for index in range(1, args.repeats + 1):
            entry, sample = capture_empty(probe, index, entry)
            report["entry"] = entry
            report["runs"].append(sample)
            print(f"Empty sample {index}: {sample['duration_seconds']:.2f}s, P95 {sample['p95_ms']:.2f}ms", flush=True)
        report["passed"] = True
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        probe.finish(write_report=False)
        report["processes"] = probe.report["processes"]
        (folder / "empty-performance.json").write_text(
            json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
