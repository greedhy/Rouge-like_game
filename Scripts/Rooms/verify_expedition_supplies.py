"""Test personal supplies, vault transfers and a purchased branch route in two isolated UE clients."""

import argparse
import re
import time
from pathlib import Path

from verify_expedition_quest_events import BranchEvents
from verify_expedition_quests_solo import SoloQuests
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT, is_camp_menu


class SuppliesRun(BranchEvents):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.report.update(mode="camp_supplies", fixture=(
            "Give only the fresh host a calibration chart for seed 36. Move the party, accelerate the "
            "elite encounter and use normal chest, merchant, exit, shop, vault and chart controls. "
            "Read back the saved and live inventory through the route observer, including item identities."
        ))

    @staticmethod
    def visible(probe, *names):
        view = probe.command("layout_widgets", ",".join(names))["recovery"]
        for name in names:
            require(view.get(name, {}).get("fits"), f"{probe.role}: missing or clipped {name}: {view}")
        return view

    def supplies(self, probe, marks, occupied, message=""):
        """Read both capacities from the actual UI, while the saved bag independently supplies its rows."""
        view = self.visible(probe, "SuppliesBalance", "SuppliesFeedback")
        text = view["SuppliesBalance"]["text"]
        feedback = view["SuppliesFeedback"]["text"]
        require(not message or feedback.startswith(message), f"{probe.role}: expected {message}, got {feedback}")
        require(f"印记 {marks} · 元素球 1" in text, f"{probe.role}: unexpected account {text}")
        bag = probe.command("route_saved")["recovery"]["bag"]
        for name, used in (("背包", len(bag)), ("仓库", occupied)):
            match = re.search(name + r"空位\s*(\d+)\s*/\s*(\d+)", text)
            require(match and int(match[2]) > 0 and int(match[2]) - int(match[1]) == used,
                    f"{probe.role}: unexpected {name} occupancy: {text}, bag={bag}")
        return {"balance": text, "feedback": feedback, "bag": bag}

    def open_supplies(self, probe, marks, occupied):
        probe.command("click", "CampQuests")
        self.balance(probe, marks, 1, False, 1)
        self.visible(probe, "CampSuppliesButton")
        probe.command("click", "CampSuppliesButton")
        return self.supplies(probe, marks, occupied)

    @staticmethod
    def close_supplies(probe):
        probe.command("click", "SuppliesBack")
        probe.command("click", "QuestBack")

    def earn_supplies(self):
        """The calibration layout deliberately differs from the unlocked branch layout."""
        self.launch("supplies", fresh=True)
        self.host.command("economy_chart", str(self.seed))
        self.lobby()
        start = self.depart(chart=True)[0]
        layout = self.load_route()
        self.checks["original_chart"] = {"seed": start["seed"], "expedition": start["expedition"]}
        self.go(self.event)
        for probe in self.members:
            self.visit_event(probe)
        self.accept(self.host, "GuardChallenge")
        self.accept(self.guest, "LostManifest")
        self.collect(self.guest)
        self.clear_room(layout, self.target("GuardChallenge"))
        self.progress(self.host, 0, 0, 1, "未接取", 4)
        self.progress(self.guest, 0, 1, 1, "未接取", 5)
        self.go(self.room(layout, "Merchant"))
        index = next(i for i, offer in enumerate(layout["offers"]) if offer["item"] == "HealthPotion")
        # On this route the guest already has the chest's potions. Buy one extra to exercise a split stack.
        for player in self.members:
            before = self.observe(player)["health_potions"]
            require((before == 0) == (player is self.host), f"Unexpected chest contents for {player.role}: {before}")
            player.command("run_click", f"RegionalOffer{index}")
            self.sample(lambda s: s["health_potions"] == before + 1, player, "Potion was not delivered")
        self.extract(self.room(layout, "Rest"))

    def purchase_and_store(self):
        self.host.command("click", "CampCartographerButton")
        self.require_disabled(self.host, "BranchChartDeparture")
        self.host.command("click", "ReturnFromChartButton")
        old_host = self.open_supplies(self.host, 4, 0)
        old_guest = self.open_supplies(self.guest, 5, 0)
        for view in (old_host, old_guest):
            require(len(view["bag"]) == 1 and view["bag"][0]["definition"] == "BackpackItem:HealthPotion",
                    f"Expected one potion stack: {view}")
        self.checks["first_delivery"] = {"host": old_host, "guest": old_guest}
        self.visible(self.host, "SuppliesBranchChart", "SuppliesConfirm", "SuppliesStoreAll")
        self.host.command("click", "SuppliesBranchChart")
        self.checks["preview_without_debit"] = self.supplies(self.host, 4, 0, "支路勘测图 · 3 枚印记")
        SoloQuests.capture(self, "branch-chart-preview")
        self.host.command("click", "SuppliesConfirm")
        self.require_disabled(self.host, "SuppliesConfirm")
        self.checks["permanent_chart"] = self.supplies(self.host, 1, 0, "兑换成功")
        self.host.command("click", "SuppliesBranchChart")
        self.require_disabled(self.host, "SuppliesConfirm")
        self.checks["already_unlocked"] = self.supplies(self.host, 1, 0)
        require("已解锁" in self.checks["already_unlocked"]["feedback"],
                "The repeat purchase must show ownership, even with insufficient remaining marks")
        self.guest.command("click", "SuppliesBranchChart")
        self.require_disabled(self.guest, "SuppliesConfirm")
        self.checks["guest_missing_resident"] = self.supplies(self.guest, 5, 0)
        require("救回绘图师" in self.checks["guest_missing_resident"]["feedback"],
                "The eligible balance must not bypass the guest's missing cartographer")
        self.host.command("click", "SuppliesStoreAll")
        self.guest.command("click", "SuppliesStoreOne")
        parked = self.supplies(self.host, 1, 1, "存入成功")
        partial = self.supplies(self.guest, 5, 1, "存入成功")
        guest_row = old_guest["bag"][0]
        require(not parked["bag"] and guest_row["quantity"] > 1
                and partial["bag"] == [{**guest_row, "quantity": guest_row["quantity"] - 1}],
                f"Deposit changed the wrong items: {parked}, {partial}")
        self.checks["stored"] = {"host": parked, "guest": partial}
        SoloQuests.capture(self, "vault-deposit")
        for probe in self.members:
            self.close_supplies(probe)
            probe.stop(through_camp=True)

    def verify_bag(self, probe, expected):
        """Allow asynchronous backpack replication before comparing the full live item rows."""
        end = time.monotonic() + self.timeout
        while time.monotonic() < end:
            bag = probe.command("route_read")["recovery"]["bag"]
            if bag == expected:
                return bag
            time.sleep(0.2)
        raise AssertionError(f"{probe.role} brought {bag}, expected {expected}")

    def launch_branch(self):
        self.launch("supplies_restart")
        for role, probe, marks in (("host", self.host, 1), ("guest", self.guest, 5)):
            current = self.open_supplies(probe, marks, 1)
            require(current["bag"] == self.checks["stored"][role]["bag"], f"{role}: cold inventory changed")
            self.checks[role + "_reopened"] = current
            self.close_supplies(probe)
        self.lobby()
        self.guest.command("click", "ReadyRoomButton")
        self.host.wait("guest is ready", lambda s: s.get("start_button_enabled"))
        self.host.command("click", "LobbyCartographerButton")
        self.visible(self.host, "BranchChartDeparture")
        SoloQuests.capture(self, "branch-chart-departure")
        self.host.command("click", "BranchChartDeparture")
        host, guest = self.ready(self.host, 2, 2), self.ready(self.guest, 3, 2)
        require(host["expedition"] == guest["expedition"] != self.checks["original_chart"]["expedition"]
                and host["seed"] == guest["seed"] == 2 and host["generation_digest"] == guest["generation_digest"],
                "LAN members did not start a fresh run on the purchased chart")
        layout = self.host.command("economy_route")["recovery"]
        self.floors.append(layout)
        require(layout["seed"] == 2 and not layout["veteran"] and len(layout["event_offers"]) == 3,
                f"Expected the normal three-offer route: {layout}")
        self.checks["branch_departure"] = {"expedition": host["expedition"], "seed": layout["seed"],
                                           "digest": host["generation_digest"]}
        for role, probe in (("host", self.host), ("guest", self.guest)):
            self.checks[role + "_departed"] = self.verify_bag(probe, self.checks["stored"][role]["bag"])
        # The guest's first rescue is on the purchased map itself. The free chart now has the same seed.
        self.clear_room(layout, self.room(layout, "Combat"))
        self.action(self.guest, "找回绘图师")
        self.guest.command("run_click", "ResidentQuest")
        # Rescue changes the LAN action into assistance for other players still in the room.
        self.action(self.guest, "帮助在场队友")
        self.extract(self.room(layout, "Rest"))

    def withdraw(self):
        for role, probe, marks in (("host", self.host, 1), ("guest", self.guest, 5)):
            before = self.open_supplies(probe, marks, 1)
            require(before["bag"] == self.checks["stored"][role]["bag"], "Travel changed the working stack")
            if probe is self.guest:
                probe.command("click", "SuppliesBranchChart")
                self.require_disabled(probe, "SuppliesConfirm")
                duplicate = self.supplies(probe, marks, 1)
                require("原勘测图已包含" in duplicate["feedback"], f"Sold the same map twice: {duplicate}")
                self.checks["guest_identical_chart_free"] = duplicate
            probe.command("click", "SuppliesTakeAll" if probe is self.host else "SuppliesTakeOne")
            restored = self.supplies(probe, marks, 0, "取回成功")
            require(restored["bag"] == self.checks["first_delivery"][role]["bag"],
                    f"Withdrawal duplicated, lost or replaced an item: {restored}")
            self.checks[role + "_restored"] = restored
            self.close_supplies(probe)
            probe.stop(through_camp=True)

    def solo_guest(self):
        player = self.guest
        player.start("supplies_solo", "guest", floor_travel=True, expedition_build=True, economy=True)
        player.command("open_character")
        character = self.checks["characters"][player.profession]
        player.wait("guest character back in camp", lambda s: is_camp_menu(s) and s.get("character") == character)
        player.command("click", "SinglePlayerButton")
        player.ready("guest_solo")
        self.checks["solo_guest_carry"] = self.verify_bag(player, self.checks["first_delivery"]["guest"]["bag"])
        player.command("run_click", "AskToLeaveExpedition")
        player.command("run_click", "ConfirmLeaveExpedition")
        player.wait("guest saved solo checkpoint", is_camp_menu)
        player.stop(through_camp=True)

    def verify(self):
        self.earn_supplies()
        self.purchase_and_store()
        self.launch_branch()
        self.withdraw()
        self.solo_guest()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--screenshots", action="store_true")
    parser.add_argument("--game-exe", type=Path, help="Development archive executable")
    parser.set_defaults(seed=36, travel=False, require_passage=True, short=False)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0:
        parser.error("Expected a new isolated run identifier and positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = SuppliesRun(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("supplies-validation.json")
    print(f"{len(runner.checks)} camp supply checks passed: {folder / 'supplies-validation.json'}")


if __name__ == "__main__":
    main()
