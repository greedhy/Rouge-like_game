"""Profile published combat and a 200-Mass stress fixture in two local Development games."""

import argparse
import json
import re
import sys
import time
from copy import copy
from pathlib import Path

from performance_trace import configure_capture, read_capture


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Scripts/Rooms"))
from verify_expedition_recovery import ExpeditionRecovery, require

ROSTER = {"normal": (25, 25), "peak": (50, 50), "mass200": (200, 25)}
SEED = 1551627514


def verify_combat_load(scene, roster, before, after, minimum_casts):
    mass, official = ROSTER[scene]
    require(roster["mass_targets"] == mass and roster["official_mass_targets"] == official
            and roster["actor_targets"] > 0, f"Wrong {scene} roster: {roster}")
    if scene == "peak":
        require("BP_GruxBoss" in roster["boss"], f"The peak scene did not spawn the second-floor guardian: {roster}")
    require(before["in_wave"] and after["in_wave"] and before["mass"] == after["mass"] == mass
            and after["actors"] >= roster["actor_targets"], f"Combat population changed: {before}, {after}")
    change = {key: after[key] - before[key] for key in
              ("mage_casts", "stander_casts", "enemy_health_loss", "party_health_loss")}
    require(change["mage_casts"] >= minimum_casts and change["stander_casts"] >= minimum_casts
            and change["enemy_health_loss"] > 0 and change["party_health_loss"] > 0,
            f"The run did not sustain real two-way combat: {change}")
    return change


class CombatPerformance(ExpeditionRecovery):
    def __init__(self, folder, args, scene, repeat):
        super().__init__(folder, args)
        self.scene = scene
        self.repeat = repeat
        self.smoke = args.smoke
        self.members = self.host, self.guest
        for probe in self.members:
            probe.viewport_size = (1920, 1080)
        self.report.update(scene=scene, repeat=repeat, smoke=args.smoke, fixture=(
            "A locally rendered LAN pair enters the actual published wave on a fixed seed. "
            "Extra test health and player mana keep the wave active while both professions use their assigned slots. "
            "The 200-Mass fixture adds the production Mass type in that room for stress sampling."
        ))

    def prepare_wave(self):
        self.pair(self.scene, new_profiles=True, floor_travel=True, expedition_build=True, economy=True, performance=True)
        self.host.command("economy_chart", str(SEED))
        self.lobby()
        host, _ = self.depart(chart=True)
        require(host["seed"] == SEED, "The production expedition did not use the fixed performance seed")
        if self.scene == "peak":
            host = self.descend_to_peak(host["world_run"])
        self.report["seed"] = host["seed"]
        self.report["generation_digest"] = host["generation_digest"]
        self.report["settings"] = {probe.role: configure_capture(probe) for probe in self.members}
        self.host.command("perf_prepare_party")
        if self.scene == "peak":
            room = self.host.command("enter_guardian")["recovery"]["room"]
        else:
            route = self.host.command("economy_route")["recovery"]["route"]
            room = next(entry["id"] for entry in route if entry["role"] == "Combat")
            self.host.command("economy_move", room)
        for probe in self.members:
            probe.wait("party entered the measured room", lambda state: state.get("current_room") == room)
        roster = self.wait_for_roster()
        self.report.update(room=room, roster=roster)
        return room, roster

    def descend_to_peak(self, previous_run):
        room = self.host.command("prepare_floor_exit")["recovery"]["exit_room"]
        for probe in self.members:
            probe.wait("party can use the staged first-floor exit",
                       lambda state: state.get("current_room") == room and state.get("can_interact"))
        for probe in self.members:
            probe.command("run_click", "DescendExpedition")
        arrivals = [probe.wait("both members joined the second floor", lambda state:
                               state.get("floor") == 2 and state.get("world_run") != previous_run
                               and state.get("generation_ready") and state.get("generation_participants") == 2
                               and state.get("run_exploring"))
                    for probe in self.members]
        require(arrivals[0]["generation_digest"] == arrivals[1]["generation_digest"],
                "The peak test party did not generate the same second floor")
        return arrivals[0]

    def wait_for_roster(self):
        deadline = time.monotonic() + self.timeout
        while time.monotonic() < deadline:
            roster = self.host.command("perf_arm_wave", self.scene)["recovery"]
            if roster["ready"]:
                return roster
        raise TimeoutError("Published wave did not finish spawning")

    def verify(self):
        room, roster = self.prepare_wave()
        mass, _ = ROSTER[self.scene]
        time.sleep(8)
        before = self.host.wait("the armed workload is fully active", lambda state:
                                state.get("perf_combat", {}).get("mass") == mass)["perf_combat"]
        self.report["before"] = before
        if not self.smoke:
            for probe in self.members:
                probe.command("perf_capture")
        errors = {probe.role: 0 for probe in self.members}
        end = time.monotonic() + (12 if self.smoke else 61)
        while time.monotonic() < end:
            for probe in self.members:
                try:
                    probe.command("perf_pulse_attack")
                except RuntimeError as error:
                    if str(error) != "No visible hostile target was available for the local input pulse":
                        raise
                    errors[probe.role] += 1
            time.sleep(2.0)
        if not self.smoke:
            self.report["captures"] = {}
            for probe in self.members:
                state = probe.wait("CSV finalized", lambda row: row.get("perf_csv") or row.get("perf_error"))
                require(state.get("current_room") == room, f"{probe.role} left the measured encounter")
                self.report["captures"][probe.role] = read_capture(probe, state)
        after = self.host.wait("measured combat state", lambda state: state.get("perf_combat"))["perf_combat"]
        self.report.update(after=after, missed_aims=errors)
        self.report["load"] = verify_combat_load(self.scene, roster, before, after, 1 if self.smoke else 6)
        # A performance fixture preserves its wave, so end the isolated processes after the CSV flush.
        for probe in self.members:
            probe.stop()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path, required=True)
    parser.add_argument("--scene", choices=ROSTER, action="append")
    parser.add_argument("--repeats", type=int, choices=(1, 2, 3), default=3)
    parser.add_argument("--smoke", action="store_true", help="Prove active combat with no performance trace")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,46}", args.run):
        parser.error("Invalid run identifier")
    args.game_exe = args.game_exe.resolve(strict=True)
    args.rhi = "d3d12"
    args.timeout = 100
    base = ROOT / "Saved/Rooms/Network"
    summary = base / args.run
    summary.mkdir(parents=True, exist_ok=False)
    scenes = tuple(dict.fromkeys(args.scene or ROSTER))
    repeats = 1 if args.smoke else args.repeats
    reports = []
    try:
        for repeat in range(1, repeats + 1):
            for scene in scenes:
                trial = copy(args)
                trial.run = f"{args.run}_{scene}_{repeat}"
                folder = base / trial.run
                folder.mkdir()
                case = CombatPerformance(folder, trial, scene, repeat)
                try:
                    case.verify()
                except Exception as error:
                    case.report["error"] = str(error)
                    raise
                finally:
                    case.finish("combat-performance.json")
                    reports.append(case.report)
                print(f"{scene} #{repeat}: {case.report['load']}", flush=True)
    finally:
        complete = len(reports) == len(scenes) * repeats
        (summary / "combat-performance.json").write_text(json.dumps(
            {"passed": complete and all(report["passed"] for report in reports), "runs": reports},
            ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
