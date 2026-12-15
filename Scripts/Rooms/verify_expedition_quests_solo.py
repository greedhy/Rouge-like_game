"""Verify quest reservations, resume, redemption, abandonment and an actual defeat in one isolated profile."""

import argparse
import re
from pathlib import Path

from verify_expedition_quests import QuestRun
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


class SoloQuests(QuestRun):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.members = (self.host,)
        self.screenshots = args.screenshots
        self.report.update(mode="standalone", fixture=(
            "One isolated Mage. Position the player and finish the actual elite wave with the economy fixture. "
            "Use the single-player menu, safe point, shop and expedition record buttons for all transactions."
        ))

    def capture(self, name):
        """Save a complete UE viewport capture before the next interaction changes the displayed page."""
        if not self.screenshots:
            return
        self.capture_camp_frame(self.host, name)

    def launch_solo(self, suffix, fresh=False):
        # The economy/layout probe requires a recovery UserDir. Only this standalone process uses it.
        player = self.host
        player.start("solo_" + suffix, "host", floor_travel=True, expedition_build=True, economy=True)
        if fresh:
            player.command("create_character", "SoloQuest", player.profession)
        else:
            player.command("open_character")
        self.wait_camp()
        character = player.wait("original solo character", lambda s: s.get("character"))["character"]
        require(character == self.checks.setdefault("character", character), "A different profile was opened")

    def clear_elite(self, label, brought):
        player = self.host
        player.command("click", "SinglePlayerButton")
        initial = player.ready(label)
        self.progress(player, 0, 0, 0, "未接取", 0)
        player.wait("only the committed orbs were brought in", lambda s: s.get("orbs") == brought)
        layout = player.command("economy_route")["recovery"]
        self.floors.append(layout)
        elite = self.room(layout, "Elite")
        self.clear_room(layout, elite)
        summary = self.progress(player, 0, 0, 1, "未接取", 2)
        player.wait("elite rewarded a temporary orb", lambda s: s.get("orbs") == brought + 1)
        self.checks[label] = {**initial, "elite_room": elite["id"], "earned": summary}
        return initial

    def clear_and_suspend(self, label, brought):
        player = self.host
        initial = self.clear_elite(label, brought)
        player.command("run_click", "AskToLeaveExpedition")
        player.command("run_click", "ConfirmLeaveExpedition")
        self.wait_camp()
        return initial

    def check_reservation(self):
        player = self.host
        player.command("click", "CampQuests")
        self.checks["pending_balance"] = self.balance(player, 0, 0, False, 0)
        offers = ("QuestOrb", "QuestPermit", "QuestBundle", "QuestConfirm")
        view = player.command("layout_widgets", ",".join(offers))["recovery"]
        for name in offers:
            require(view.get(name, {}).get("fits"), f"Missing or clipped reserved shop offer: {name}")
            self.require_disabled(player, name)
        self.checks["reserved_offers_disabled"] = list(offers)
        player.command("click", "QuestBack")

    def check_defeat(self):
        """Let actual enemies down the character while the earned marks are still provisional."""
        player = self.host
        self.clear_elite("before_defeat", 2)
        self.go(self.room(self.floors[-1], "Combat"))
        failed = player.wait("party wipe", lambda s: s.get("run_failure"), allow_run_failure=True)
        require(failed["run_failure"] == "AllPlayersDown", "The encounter did not reach normal defeat")
        player.send("observe_recovery")
        player.wait("defeat receipt closed the ticket", lambda s: s.get("last_id") == player.command_id
                    and s.get("recovery", {}).get("ticket_closed"), allow_run_failure=True)
        player.stop()
        self.launch_solo("after_defeat")
        player.command("click", "CampQuests")
        self.checks["defeated_without_credit"] = self.balance(player, 0, 2, False, 1)
        player.command("click", "QuestBack")

    def verify(self):
        player = self.host
        self.launch_solo("fresh", fresh=True)
        self.capture("camp-menu")
        initial = self.clear_and_suspend("first", 0)
        self.check_reservation()
        player.command("click", "ExpeditionRecordButton")
        player.command("click", "ResumeExpedition")
        resumed = player.ready("restored")
        require(all(initial[key] == resumed[key] for key in ("character", "expedition", "seed", "floor",
                                                            "generation_digest"))
                and resumed["safe_room"] == self.checks["first"]["elite_room"]
                and resumed["world_run"] != initial["world_run"], "Incorrect solo checkpoint after resume")
        self.checks["restored"] = {**resumed, "earned": self.progress(player, 0, 0, 1, "未接取", 2)}
        rest = self.room(self.floors[0], "Rest")
        self.go(rest)
        player.wait("optional oath at the rest room", lambda s: s.get("can_accept_quest"))
        self.capture("rest-contract")
        player.command("run_click", "ExtractExpedition")
        self.wait_camp()
        player.command("click", "CampQuests")
        self.checks["extracted"] = self.balance(player, 2, 1, False, 1)
        player.command("click", "QuestOrb")
        self.capture("quest-shop")
        player.command("click", "QuestConfirm")
        self.require_disabled(player, "QuestConfirm")
        self.checks["redeemed"] = self.balance(player, 0, 2, False, 1)
        player.command("click", "QuestBack")
        player.stop(through_camp=True)

        self.launch_solo("cold")
        player.command("click", "CampQuests")
        self.checks["cold_readback"] = self.balance(player, 0, 2, False, 1)
        player.command("click", "QuestBack")
        second = self.clear_and_suspend("second", 2)
        require(second["expedition"] != initial["expedition"], "New run reused a settled expedition")
        player.command("click", "ExpeditionRecordButton")
        player.command("click", "AbandonExpedition")
        player.command("click", "ConfirmAbandonExpedition")
        player.wait("the active run was explicitly abandoned",
                    lambda s: "已保存本次远征决定" in s.get("receipt_feedback", ""))
        player.command("click", "BackFromRecord")
        player.command("click", "CampQuests")
        self.checks["abandoned_without_credit"] = self.balance(player, 0, 2, False, 1)
        player.command("click", "QuestBack")
        self.check_defeat()
        player.stop(through_camp=True)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.set_defaults(short=True)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--screenshots", action="store_true", help="Capture the camp, rest event and purchase preview")
    parser.add_argument("--game-exe", type=Path, help="Development archive executable")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0:
        parser.error("Invalid run identifier or timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = SoloQuests(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("quest-solo-validation.json")
    print(f"{len(runner.checks)} standalone commission checks passed: {folder / 'quest-solo-validation.json'}")


if __name__ == "__main__":
    main()
