"""Compare ordinary and veteran expeditions on the same published layout seeds."""

import argparse
import json
import math
import re
import time
from copy import copy
from pathlib import Path

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT, is_camp_menu


class EconomyRun(ExpeditionRecovery):
    def __init__(self, folder, args, seed, veteran):
        super().__init__(folder, args)
        self.seed = seed
        self.veteran = veteran
        self.members = self.host, self.guest
        self.floors = []
        self.report.update({
            "fixture": (
                "Use fresh, independent profiles and the same unlocked chart. Move the party between real "
                "rooms and complete every main-path encounter plus the bounty with scripted lethal damage. "
                "Set half health/mana at each merchant, then use the actual shop, inventory, build, and exit "
                "requests. Leave run augment cards unselected for both trials."
            ),
            "mode": "veteran" if veteran else "normal",
            "floors": self.floors,
        })

    @staticmethod
    def observe(probe):
        return probe.command("economy_player")["recovery"]

    def sample(self, predicate, probe, description):
        until = time.monotonic() + self.timeout
        last = {}
        while time.monotonic() < until:
            last = self.observe(probe)
            if predicate(last):
                return last
        raise AssertionError(f"{description}: {last}")

    def travel(self):
        self.pair("route", new_profiles=True, floor_travel=True, expedition_build=True, economy=True)
        self.host.command("economy_chart", str(self.seed))
        self.lobby()
        self.guest.command("click", "ReadyRoomButton")
        self.host.wait("the guest was ready before selecting the challenge",
                       lambda s: s.get("start_button_enabled"))
        self.host.command("click", "LobbyCartographerButton")
        if self.veteran:
            self.host.command("click", "VeteranChartButton")
            self.guest.wait("veteran mode replicated and invalidated the old ready confirmation",
                            lambda s: s.get("lobby_veteran") and not s.get("local_ready"))
            self.guest.command("click", "ReadyRoomButton")
            self.host.wait("the same guest confirms the new challenge", lambda s: s.get("start_button_enabled"))
            self.host.command("click", "StartRoomButton")
        else:
            self.host.command("click", "ChartDepartureButton")
        host, guest = (self.ready(probe, mode, 2) for probe, mode in zip(self.members, (2, 3)))
        require(host["seed"] == guest["seed"] == self.seed, "Both participants must use the planned chart")
        return host["expedition"]

    def go(self, room):
        self.host.command("economy_move", room["id"])
        for probe in self.members:
            probe.wait(f"{probe.profession} reaches {room['id']}", lambda s: s.get("current_room") == room["id"])
            if room["role"] in ("Rest", "Merchant"):
                probe.wait("the real service is within range", lambda s: s.get("can_interact"))

    def clear(self, room, floor, before):
        waves = []
        next_wave = time.monotonic() + self.timeout
        while time.monotonic() < next_wave:
            result = self.host.command("economy_wave", room["id"])["recovery"]
            if result["cleared"]:
                break
            if result["ready"]:
                require(not waves or waves[-1]["wave"] < result["wave"], "A completed wave was awarded twice")
                waves.append(result)
                next_wave = time.monotonic() + self.timeout
        else:
            raise AssertionError(f"{room['id']} did not clear and save after the required enemies died")
        expected = floor[room["role"].lower() + "_coins"] + room.get("bonus", 0)
        require(len(waves) == (2 if room["role"] == "Combat" else 1), f"Unexpected wave count in {room['id']}")
        earned = {}
        for probe, start in zip(self.members, before):
            end = probe.wait(f"{probe.profession} receives {room['id']} coins",
                             lambda s: s.get("coins", 0) >= start + expected)["coins"]
            require(end == start + expected, f"{probe.profession} gained {end - start} instead of {expected} coins")
            earned[probe.profession] = end - start
        return {"room": room["id"], "role": room["role"], "bounty": room["bounty"],
                "coins": earned, "waves": waves}

    def buy_and_use(self, room, layout, probe, item, count_key, resource):
        index, offer = next((index, entry) for index, entry in enumerate(layout["offers"]) if entry["item"] == item)
        before = self.observe(probe)
        price = offer["price"]
        require(before["coins"] >= price, f"{probe.profession} cannot afford {item} at {room}: {before}")
        button = f"RegionalOffer{index}"
        probe.command("run_click", button)
        purchased = self.sample(lambda row: row["coins"] == before["coins"] - price
                                and row[count_key] == before[count_key] + 1,
                                probe, f"{probe.profession} purchase did not debit and deliver {item}")
        probe.send("run_click", button)
        denied = probe.wait("the bought offer is no longer available",
                            lambda s: s.get("last_id") == probe.command_id)
        require(denied["command_error"] == f"Run button missing, hidden or disabled: {button}",
                "The same personal merchandise can be bought twice")
        probe.command("economy_potion", item)
        used = self.sample(lambda row: row[count_key] == before[count_key] and row[resource] > purchased[resource],
                           probe, f"{item} did not restore {resource} and consume exactly one item")
        require(used["coins"] == purchased["coins"], f"Using {item} charged again")
        restored = used[resource] - purchased[resource]
        require(math.isclose(restored, 25.0, abs_tol=0.01),
                f"{probe.profession} used one {item} but recovered {restored:g} {resource} instead of 25")
        return {"room": room, "item": item, "coin_cost": price, "coins_before": before["coins"],
                "coins_after": used["coins"], "potions_used": 1, "restored": restored}

    def first_build(self, rest, cleared):
        choices = ((self.host, "FirstProfessionBuild", "SafeRoomRune", "firebolt_chain"),
                   (self.guest, "FirstProfessionBuild", "SecondProfessionBuild", "hammer_claimed"))
        builds = {}
        for probe, declined, picked, flag in choices:
            before = self.observe(probe)
            require(before["orbs"] >= 1, f"{probe.profession} reached the first rest without the elite orb")
            probe.command("run_click", declined)
            preview = probe.wait("preview displays the unchosen route", lambda s: s.get("build_preview"))
            probe.command("run_click", "CancelProfessionBuild")
            probe.wait("preview closed without paying", lambda s: not s.get("build_preview"))
            require(self.observe(probe)["orbs"] == before["orbs"], "Cancelling a build spent an orb")
            probe.command("run_click", picked)
            probe.wait("the chosen build is ready for confirmation", lambda s: s.get("build_preview"))
            probe.command("run_click", "ConfirmProfessionBuild")
            state = probe.wait(f"{probe.profession} completed its first build",
                               lambda s: s.get(flag) and s.get("orbs") == before["orbs"] - 1)
            if probe is self.guest:
                probe.command("equip_recovery_weapon")
                self.sample(lambda row: row["hammer_equipped"], probe, "Stander did not equip the purchased hammer")
            builds[probe.profession] = {
                "room": rest, "cleared_rooms": cleared, "orbs_spent": before["orbs"] - state["orbs"],
                "choice": "FireBoltChain" if probe is self.host else "Hammer",
                "preview_cancelled": preview["build_preview_text"],
            }
        return builds

    def run_floor(self, number):
        layout = self.host.command("economy_route")["recovery"]
        require(layout["veteran"] == self.veteran, f"Floor {number} lost its selected difficulty")
        self.floors.append(layout)
        layout["start_coins"] = {p.profession: self.observe(p)["coins"] for p in self.members}
        layout["clears"], layout["shop"] = [], {}
        main = [room for room in layout["route"] if not room["bounty"]]
        bounty, = (room for room in layout["route"] if room["bounty"])
        rest = next(room for room in reversed(main) if room["role"] == "Rest")
        main.insert(main.index(rest), bounty)
        for room in main:
            before = [p.read_state()["coins"] for p in self.members]
            self.go(room)
            role = room["role"]
            if role in ("Combat", "Elite", "Boss"):
                layout["clears"].append(self.clear(room, layout, before))
            if role == "Merchant":
                layout["shop"]["Mage"] = self.buy_and_use(
                    room["id"], layout, self.host, "ManaPotion", "mana_potions", "mana")
                layout["shop"]["Stander"] = self.buy_and_use(
                    room["id"], layout, self.guest, "HealthPotion", "health_potions", "health")
            if room == rest and number == 1:
                layout["first_builds"] = self.first_build(room["id"], len(layout["clears"]))
        self.host.command("gather_guardian_exit")
        for probe in self.members:
            probe.wait("the cleared guardian exit is ready for the original party",
                       lambda s: s.get("current_room") == main[-1]["id"] and s.get("can_interact"))
        ending = {p.profession: self.observe(p) for p in self.members}
        layout["end_coins"] = {career: row["coins"] for career, row in ending.items()}
        layout["unselected_augment_cards"] = {career: row["unchosen_cards"] for career, row in ending.items()}
        require(all(row["chosen_cards"] == 0 for row in ending.values()), "The sampled path used an optional augment")
        for career, start in layout["start_coins"].items():
            income = sum(row["coins"][career] for row in layout["clears"])
            spend = layout["shop"][career]["coin_cost"]
            require(layout["end_coins"][career] == start + income - spend,
                    f"Floor {number}, {career}: some gold was not accounted for")
        layout["decision"] = "DescendExpedition" if number == 1 else "ExtractExpedition"
        for probe in self.members:
            probe.command("run_click", layout["decision"])

    def verify(self):
        expedition = self.travel()
        self.run_floor(1)
        for probe in self.members:
            probe.wait("the original party arrived on floor two", lambda s: s.get("expedition") == expedition
                       and s.get("floor") == 2 and s.get("generation_ready") and s.get("run_exploring"))
        self.run_floor(2)
        require(self.floors[1]["start_coins"] == self.floors[0]["end_coins"], "Descent changed one of the personal ledgers")
        for probe in self.members:
            probe.wait("the chosen extraction returned to camp",
                       is_camp_menu)
        receipt = self.host.command("read_guardian_settlement", expedition)["recovery"]
        require(receipt["extracted"] and receipt["floor"] == 2, "The run did not commit the selected extraction")
        self.checks["extraction"] = receipt
        for probe in self.members:
            probe.stop()
        self.report["passed"] = True


def compare(normal, veteran):
    differences = []
    for floor, (ordinary, challenge) in enumerate(zip(normal, veteran), 1):
        require(ordinary["seed"] == challenge["seed"] and ordinary["offers"] == challenge["offers"],
                "The comparison must keep the seed and shop prices constant")
        extra = 0
        for a, b in zip(ordinary["route"], challenge["route"], strict=True):
            if not a["bounty"]:
                require(a == b, "Veteran mode changed the main layout or ordinary formation")
                continue
            require(a["id"] == b["id"] and a["formation"] == b["formation"] and (a["x"], a["y"]) == (b["x"], b["y"]),
                    "Veteran mode changed the location or roster of the bounty")
            extra = b["bonus"] - a["bonus"]
            require(extra == a["bonus"] and abs(b["health_scale"] / a["health_scale"] - 1.25) < 0.001,
                    "The veteran route did not apply its promised bonus and health multiplier")
        require(extra > 0, "The comparison never reached a bounty")
        defenders = []
        for run in (ordinary, challenge):
            encounter, = (row for row in run["clears"] if row["bounty"])
            defenders.append({actor["class"]: actor["max_health"]
                              for wave in encounter["waves"] for actor in wave["actors"]})
        shared = defenders[0].keys() & defenders[1].keys()
        verified = sorted(name for name in shared if abs(defenders[1][name] / defenders[0][name] - 1.25) < 0.001)
        require(verified, "No observed bounty guards gained the authored additional health")
        balances = {}
        for profession in ("Mage", "Stander"):
            earned = [row["end_coins"][profession] - row["start_coins"][profession]
                      for row in (ordinary, challenge)]
            require(earned[1] - earned[0] == extra, "Unexpected difference outside the advertised bonus")
            balances[profession] = {"normal_net_coins": earned[0], "veteran_net_coins": earned[1],
                                    "extra_reward": extra, "potions_used_each": 1}
        differences.append({"floor": floor, "seed": ordinary["seed"], "comparison": balances,
                            "observed_guard_classes_with_25_percent_more_health": verified})
    return differences


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--seed", type=int, action="append", required=True)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=50)
    parser.add_argument("--game-exe", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,36}", args.run) or len(set(args.seed)) != len(args.seed):
        parser.error("Use a fresh run name and distinct seeds")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/ExpeditionValidation" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    report = {"passed": False, "comparisons": []}
    try:
        for seed in args.seed:
            pair = []
            for veteran in (False, True):
                run_args = copy(args)
                run_args.run = f"{args.run}_{seed}_{'veteran' if veteran else 'normal'}"
                trial = ROOT / "Saved/Rooms/Network" / run_args.run
                trial.mkdir(parents=True, exist_ok=False)
                runner = EconomyRun(trial, run_args, seed, veteran)
                try:
                    runner.verify()
                except Exception as error:
                    runner.report["error"] = str(error)
                    raise
                finally:
                    runner.finish("economy-validation.json")
                pair.append(runner.floors)
            report["comparisons"].append({"seed": seed, "floors": compare(*pair)})
        report["passed"] = True
    finally:
        (folder / "economy-comparison.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n",
                                                        encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False))


if __name__ == "__main__":
    main()
