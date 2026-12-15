"""Read-only supplies and baseline preservation on a new character and on a suspended expedition."""

import argparse
import re
from pathlib import Path

from verify_expedition_quests_solo import SoloQuests
from verify_expedition_resume import ROOT
from verify_expedition_recovery import require


class SupplyLocks(SoloQuests):
    def inspect_supplies(self, label):
        player = self.host
        player.command("click", "CampQuests")
        player.command("click", "CampSuppliesButton")
        controls = ("SuppliesBalance", "SuppliesEquipped", "SuppliesFeedback", "SuppliesUsage",
                    "SuppliesStoreOne", "SuppliesStoreAll", "SuppliesTakeOne", "SuppliesTakeAll",
                    "SuppliesForgeKit", "SuppliesClassPattern", "SuppliesBranchChart", "SuppliesTutorKit",
                    "SuppliesConfirm", "SuppliesBack")
        view = player.command("layout_widgets", ",".join(controls))["recovery"]
        self.checks[label] = view
        self.capture(label)
        for name in controls:
            require(view.get(name, {}).get("fits"), f"Missing or clipped control {name}: {view.get(name)}")
        for name in ("SuppliesConfirm", "SuppliesStoreOne", "SuppliesStoreAll", "SuppliesTakeOne", "SuppliesTakeAll"):
            self.require_disabled(player, name)
        player.command("click", "SuppliesBack")
        player.command("click", "QuestBack")

    def verify(self):
        self.launch_solo("supply_locks", fresh=True)
        self.inspect_supplies("before_first_departure")
        self.clear_and_suspend("pending_elite", 0)
        self.inspect_supplies("reserved")
        self.check_reservation()
        player = self.host
        player.command("click", "ExpeditionRecordButton")
        player.command("click", "ResumeExpedition")
        restored = player.ready("restored")
        require(restored["expedition"] == self.checks["pending_elite"]["expedition"], "Wrong expedition")
        self.extract(self.room(self.floors[-1], "Rest"))
        player.command("click", "CampQuests")
        self.checks["extracted"] = self.balance(player, 2, 1, False, 1)
        player.command("click", "QuestBack")
        player.stop(through_camp=True)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--screenshots", action="store_true")
    parser.add_argument("--game-exe", type=Path)
    parser.set_defaults(short=True, rhi="d3d11")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run name")
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = SupplyLocks(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("supply-locks-validation.json")


if __name__ == "__main__":
    main()
