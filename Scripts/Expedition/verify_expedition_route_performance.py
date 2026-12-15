"""Measure a real LAN encounter from movement and terrain casting through loot pickup."""

import argparse
import re
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from performance_trace import configure_capture, read_capture
from verify_combat_performance import ROOT, SEED

sys.path.insert(0, str(ROOT / "Scripts/Rooms"))
from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import is_camp_menu


class RoutePerformance(ExpeditionRecovery):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.smoke = args.smoke
        self.members = {"RecoveryHost": self.host, "RecoveryGuest": self.guest}
        for probe in self.members.values():
            probe.viewport_size = (1920, 1080)
        self.report.update(seed=SEED, fixture=(
            "The pair walks through the generated entrance with Enhanced Input. The isolated Mage equips water in slot four. "
            "The players use the stress fixture's health reserves. The enemies keep their authored health and die through the "
            "production damage service. Loot, guest pickup, exit voting and persistence use the real transactions."
        ), settings={})

    @staticmethod
    def sample(probe):
        return probe.command("route_read")["recovery"]

    def observe(self, probe, description, predicate, timeout=10):
        until = time.monotonic() + timeout
        observed = {}
        while time.monotonic() < until:
            observed = self.sample(probe)
            if predicate(observed):
                return observed
        raise AssertionError(f"{description}: {observed}")

    def walk(self, destination, players, minimum_distance=75):
        paths = self.host.command("route_plan", destination)["recovery"]
        for name in players:
            self.members[name].command("route_walk", paths[name])
        with ThreadPoolExecutor(max_workers=len(players)) as executor:
            observations = {name: executor.submit(self.observe, self.members[name], "local movement reached destination",
                                                  lambda row: row.get("walk") != "moving", 20) for name in players}
            result = {name: observation.result() for name, observation in observations.items()}
        for name, row in result.items():
            require(row.get("walk") == "arrived" and row["walk_distance"] >= minimum_distance,
                    f"The real movement input did not reach its destination for {name}: {row}")
        return result

    def arm_first_wave(self):
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            wave = self.host.command("perf_arm_wave", "route")["recovery"]
            if wave["ready"]:
                return wave
        raise TimeoutError("The authored combat wave did not enter the ready state")

    def clear_room(self, room):
        deadline = time.monotonic() + 18
        waves = []
        while time.monotonic() < deadline:
            state = self.host.command("economy_wave", room)["recovery"]
            if state["cleared"]:
                require(len(waves) == 2 and waves[-1]["actors"] and waves[-1]["mass"] > 0,
                        f"The normal room did not finish both production waves: {waves}")
                return waves
            if state["ready"]:
                waves.append(state)
        raise TimeoutError("The real encounter did not finish and produce its room reward")

    def attack_wave(self):
        deadline = time.monotonic() + 8
        check = {}
        while time.monotonic() < deadline:
            for probe in self.members.values():
                try:
                    probe.command("perf_pulse_attack")
                except RuntimeError as error:
                    if str(error) != "No visible hostile target was available for the local input pulse":
                        raise
            time.sleep(0.7)
            check = self.host.read_state().get("perf_combat", {})
            if all(check.get(key, 0) > 0 for key in ("mage_casts", "stander_casts", "enemy_health_loss")):
                return check
        raise AssertionError(f"Both assigned attacks must fire and the wave must take real damage: {check}")

    @staticmethod
    def instances(observation, field):
        return {item["instance"]: item for item in observation[field]}

    def collect(self, baseline):
        def room_rewards(observation):
            # On the fixed first combat room, the clear reward uses room level 2. Elite kills can also drop level 3 gear.
            return {item["instance"] for item in observation["drops"]
                    if item["item_level"] == 2 and item["instance"] not in baseline}

        dropped = self.observe(self.host, "two generated room-equipment actors", lambda row: len(room_rewards(row)) >= 2)
        new_drops = room_rewards(dropped)
        require(len(new_drops) == 2, "The first room must award exactly two room-level equipment items")
        view = self.observe(self.guest, "guest sees the server's room-equipment identities", lambda row:
                            new_drops <= self.instances(row, "drops").keys())
        item = min((entry for entry in view["drops"] if entry["instance"] in new_drops),
                   key=lambda entry: entry["distance"])
        walk_distance = self.walk(item["point"], ("RecoveryGuest",), 0)["RecoveryGuest"]["walk_distance"]
        self.guest.command("route_pickup")
        picked = self.observe(self.guest, "guest's backpack received the exact ground instance", lambda row:
                              item["instance"] in self.instances(row, "bag"))
        delivered = self.instances(picked, "bag")[item["instance"]]
        require(all(delivered[key] == item[key] for key in delivered), "The pickup modified the item's identity or roll")
        gone = self.observe(self.host, "collected instance retires on the server", lambda row:
                            item["instance"] not in self.instances(row, "drops"))
        require(item["instance"] not in self.instances(gone, "bag"), "Shared loot entered the host's bag too")
        self.checks["pickup"] = {"item": delivered, "replicated_drops": sorted(new_drops),
                                 "guest_walk_cm": walk_distance}
        return delivered

    def verify(self):
        self.pair("journey", new_profiles=True, floor_travel=True, expedition_build=True, economy=True, performance=True)
        self.host.command("economy_chart", str(SEED))
        self.lobby()
        first, _ = self.depart(chart=True)
        require(first["seed"] == SEED, "The production route did not use the calibration chart")
        self.sample(self.host)
        self.report["settings"] = {probe.role: configure_capture(probe) for probe in self.members.values()}
        route = self.host.command("economy_route")["recovery"]["route"]
        combat = next(room["id"] for room in route if room["role"] == "Combat")
        rest = next(room["id"] for room in route if room["role"] == "Rest")
        self.host.command("route_grant_water")
        self.host.command("perf_prepare_party")
        capture_start = time.monotonic()
        if not self.smoke:
            for probe in self.members.values():
                probe.command("perf_capture")
        walk = self.walk(combat, self.members, 900)
        for probe in self.members.values():
            probe.wait("both moved into the real combat room", lambda row: row.get("current_room") == combat)
        self.checks["movement"] = {key: row["walk_distance"] for key, row in walk.items()}
        self.checks["authority_movement"] = self.sample(self.host)["party_positions"]
        print("Both characters walked from the entrance into the combat room", flush=True)
        self.checks["first_wave"] = self.arm_first_wave()
        self.host.command("route_cast_water")
        owner = self.observe(self.host, "authored water terrain applied Wet to live Mass targets", lambda row:
                             row["wet_mass"] > 0 and row["water"])
        remote = self.observe(self.guest, "water terrain replicated to the remote player", lambda row:
                              row["water"] == owner["water"])
        self.checks["water"] = {"host_wet_mass": owner["wet_mass"], "host": owner["water"], "guest": remote["water"]}
        print("The water field replicated and applied Wet to live Mass targets", flush=True)
        self.checks["attack"] = self.attack_wave()
        self.observe(self.guest, "the remote water surface expired", lambda row: not row["water"])
        baseline = set(self.instances(self.sample(self.host), "drops"))
        self.checks["waves"] = self.clear_room(combat)
        item = self.collect(baseline)
        self.checks["pickup_elapsed_seconds"] = round(time.monotonic() - capture_start, 3)
        print("Both production waves cleared and the guest picked up a rolled item", flush=True)

        if not self.smoke:
            require(self.checks["pickup_elapsed_seconds"] < 62, "The complete activity must fit inside both CSV captures")
            self.report["captures"] = {}
            for probe in self.members.values():
                state = probe.wait("route CSV is saved", lambda row: row.get("perf_csv") or row.get("perf_error"))
                self.report["captures"][probe.role] = read_capture(probe, state)

        self.host.command("economy_move", rest)
        for probe in self.members.values():
            probe.wait("the official early-exit service is available", lambda row:
                       row.get("current_room") == rest and row.get("can_interact"))
        for probe in self.members.values():
            probe.command("run_click", "ExtractExpedition")
        for probe in self.members.values():
            probe.wait("extraction returned the player to camp", lambda row:
                       is_camp_menu(row) and not row.get("busy"))
        for probe in self.members.values():
            probe.stop()
        self.pair("cold", floor_travel=True, expedition_build=True, economy=True)
        for name, probe in self.members.items():
            result = self.instances(probe.command("route_saved")["recovery"], "bag")
            require(result.get(item["instance"]) == (item if name == "RecoveryGuest" else None),
                    "Cold local inventory did not preserve the rolled item on the proper character")
            probe.stop()
        self.checks["cold_guest_item"] = item
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", required=True, type=Path)
    parser.add_argument("--smoke", action="store_true")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    args.game_exe = args.game_exe.resolve(strict=True)
    # The capture window lasts 64 seconds and the CSV writer flushes after it closes.
    args.rhi, args.timeout = "d3d12", 95
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    trial = RoutePerformance(folder, args)
    try:
        trial.verify()
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("route-performance.json")
    print(f"Route validation passed: {folder / 'route-performance.json'}")


if __name__ == "__main__":
    main()
