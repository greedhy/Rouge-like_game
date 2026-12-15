"""Sample memory across repeated floor changes in the same two Development game processes."""

import argparse
import csv
import re
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from statistics import linear_regression

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT, is_camp_menu


SEED = 1551627514
METRICS = ("physical_bytes", "peak_physical_bytes", "virtual_bytes", "uobject_slots_in_use", "world_actors",
           "dungeon_worlds")
SAMPLE_COLUMNS = ("cycle", "phase", "sample", "elapsed_seconds", "role", "pid", "world", "floor", "world_run",
                  *METRICS)


class TransitionMemory(ExpeditionRecovery):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.cycles = args.transitions
        self.tail_seconds = args.tail_seconds
        self.idle_every = args.idle_every
        self.start_time = time.monotonic()
        self.members = {"host": self.host, "guest": self.guest}
        self.samples = []
        self.transfers = []
        self.report.update({
            "first_floor_seed": SEED,
            "fixture": "Use the same characters and chart each time. Move the party to the authored guardians, "
                       "kill spawned targets through the damage service and vote at the real exits. "
                       "Keep both processes open and let UE run its usual garbage collection.",
            "transitions": self.transfers,
            "samples_file": "transition-memory-samples.csv",
            "idle_checkpoint_spacing": self.idle_every,
            "idle_checkpoint_seconds": self.tail_seconds,
        })

    def sample(self, cycle, phase, expected_world, floor=0, *, delay=2.0, count=3):
        with ThreadPoolExecutor(max_workers=len(self.members)) as executor:
            for index in range(1, count + 1):
                if index > 1:
                    time.sleep(delay)
                requests = {role: executor.submit(probe.command, "transition_memory_sample")
                            for role, probe in self.members.items()}
                for role, request in requests.items():
                    state = request.result()
                    require(state.get("world") == expected_world and state.get("floor", 0) == floor,
                            f"{role} moved to the wrong world during the {phase} sample")
                    values = state["recovery"]
                    require(all(isinstance(values.get(key), (int, float)) and values[key] >= 0 for key in METRICS)
                            and values["physical_bytes"] > 0 and values["uobject_slots_in_use"] > 0,
                            f"{role} returned incomplete engine counters: {values}")
                    self.samples.append({
                        "cycle": cycle, "phase": phase, "sample": index,
                        "elapsed_seconds": round(time.monotonic() - self.start_time, 3),
                        "role": role, "pid": self.members[role].process.pid, "world": expected_world,
                        "floor": floor, "world_run": state.get("world_run", ""),
                        **{key: int(values[key]) for key in METRICS},
                    })

    def clear_guardian(self, floor):
        setup = self.host.command("enter_guardian")["recovery"]
        room = setup["room"]
        until = time.monotonic() + self.timeout
        wave = None
        while time.monotonic() < until:
            state = self.host.command("economy_wave", room)["recovery"]
            if state["cleared"]:
                break
            if state["ready"]:
                require(wave is None and state["actors"] and state["mass"] > 0,
                        f"Floor {floor} must clear one authored guardian wave with Actor and Mass enemies")
                wave = state
        else:
            raise TimeoutError(f"Floor {floor} guardian wave did not resolve")
        require(wave is not None, f"Floor {floor} guardian cleared before the probe observed the authored wave")
        self.host.command("gather_guardian_exit")
        for probe in self.members.values():
            probe.wait(f"floor {floor} guardian exit is ready on both ends",
                       lambda s: s.get("current_room") == room and s.get("can_interact"))
        return room, {"actors": len(wave["actors"]), "mass": wave["mass"]}

    def run_expeditions(self):
        self.pair("memory", new_profiles=True, floor_travel=True, expedition_build=True, economy=True)
        self.host.command("economy_chart", str(SEED))
        self.sample(0, "camp_baseline", "L_Sanctuary")
        layouts = None
        for cycle in range(1, self.cycles + 1):
            self.lobby()
            before = self.depart(chart=True)
            require(all(s["seed"] == SEED and s.get("floor") == 1 for s in before),
                    "The selected chart did not reproduce the same first floor")
            self.sample(cycle, "floor_1_entry", "L_RoguelikeRun", 1)
            _, first_wave = self.clear_guardian(1)
            for probe in self.members.values():
                probe.command("run_click", "DescendExpedition")
            after = [probe.wait("the original participant reached the second floor", lambda s: s.get("floor") == 2
                                and s.get("generation_ready") and s.get("run_exploring")
                                and s.get("generation_participants") == 2 and s.get("current_room") == "R00")
                     for probe in self.members.values()]
            for source, target in zip(before, after):
                require(target["character"] == source["character"] and target["expedition"] == source["expedition"]
                        and target["world_run"] != source["world_run"],
                        "A floor change lost or duplicated the original party")
            first, second = before[0], after[0]
            require(second["generation_digest"] == after[1]["generation_digest"],
                    "Guest joined a different second-floor layout")
            fingerprints = [(s["seed"], s["generation_digest"]) for s in (first, second)]
            require(layouts is None or fingerprints == layouts, "Layout changed between memory samples")
            layouts = fingerprints
            self.sample(cycle, "floor_2_entry", "L_RoguelikeRun", 2)
            room, second_wave = self.clear_guardian(2)
            for probe in self.members.values():
                probe.command("run_click", "ExtractExpedition")
            for probe in self.members.values():
                probe.wait("extraction returned the same process to camp",
                           lambda s: is_camp_menu(s) and not s.get("busy"))
                require(self.observe(probe)["ticket_closed"], "The extracted participant did not receive a receipt")
            self.sample(cycle, "camp_after_extraction", "L_Sanctuary")
            self.transfers.append({"cycle": cycle, "expedition": second["expedition"],
                                   "floor_1_world_run": first["world_run"], "floor_2_world_run": second["world_run"],
                                   "floor_2_seed": second["seed"], "floor_2_digest": second["generation_digest"],
                                   "exit_room": room, "guardian_waves": [first_wave, second_wave]})
            print(f"{cycle}/{self.cycles}: both players reached floor 2 and extracted", flush=True)
            if self.idle_every and cycle < self.cycles and cycle % self.idle_every == 0:
                self.sample(cycle, "camp_idle_checkpoint", "L_Sanctuary", delay=self.tail_seconds / 3, count=4)

        if self.tail_seconds:
            self.sample(self.cycles, "camp_idle_tail", "L_Sanctuary", delay=self.tail_seconds / 3, count=4)
        for probe in self.members.values():
            probe.stop()
        self.checks["completed_transitions"] = len(self.transfers)
        self.checks["layouts"] = layouts
        require(len({run["expedition"] for run in self.transfers}) == self.cycles,
                "The test reused an expedition instead of creating a new pair of layouts")
        self.report["passed"] = True

    def finish(self):
        with (self.folder / self.report["samples_file"]).open("w", encoding="utf-8", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=SAMPLE_COLUMNS)
            writer.writeheader()
            writer.writerows(self.samples)
        summary = {}
        for role in self.members:
            summary[role] = {}
            for phase in ("floor_1_entry", "floor_2_entry", "camp_after_extraction"):
                # Compare the last sample at each checkpoint. Start the trend at cycle three after asset warm-up.
                samples = [row for row in self.samples if row["role"] == role and row["phase"] == phase
                           and row["sample"] == 3 and row["cycle"] >= 3]
                if len(samples) < 2:
                    continue
                summary[role][phase] = {}
                for key in METRICS:
                    values = [row[key] for row in samples]
                    slope, _ = linear_regression([row["cycle"] for row in samples], values)
                    summary[role][phase][key] = {"min": min(values), "max": max(values), "first": values[0],
                                                 "last": values[-1], "slope_per_transition": slope}
        self.report["settled_trends_from_cycle_3"] = summary
        super().finish("transition-memory-validation.json")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path, required=True)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d12")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--transitions", type=int, default=10)
    parser.add_argument("--tail-seconds", type=int, default=65)
    parser.add_argument("--idle-every", type=int, default=0,
                        help="Also take a camp idle sample series after each N transitions")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.transitions < 1 or args.timeout < 1 or args.tail_seconds < 0:
        parser.error("Transitions and timeout must be positive, and tail time must be nonnegative")
    if args.idle_every < 0 or (args.idle_every and not args.tail_seconds):
        parser.error("Idle checkpoint spacing must be nonnegative and requires a positive idle time")
    args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = TransitionMemory(folder, args)
    try:
        runner.run_expeditions()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish()
    print(f"Report: {folder / 'transition-memory-validation.json'}")


if __name__ == "__main__":
    main()
