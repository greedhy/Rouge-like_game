"""Prove that the game reads an edited JSON field and writes nested checkpoints without touching player saves."""

import argparse
import json
import re
from pathlib import Path

from verify_expedition_quests_solo import SoloQuests
from verify_expedition_recovery import require
from verify_expedition_resume import EDITOR, ROOT


class JsonProfile(SoloQuests):
    def verify(self, alternate_editor=False):
        self.report.update(fixture="Edit an isolated character between cold launches. Verify the balance in camp.")
        packaged = self.host.game_exe
        if alternate_editor:
            self.report["launch_order"] = [str(packaged), str(EDITOR), str(packaged), str(EDITOR)]
        self.launch_solo("create", fresh=True)
        self.clear_elite("seed", 0)
        self.extract(self.room(self.floors[-1], "Rest"))
        self.host.stop(through_camp=True)
        directory = self.folder / "User-host/Saved/SaveGames"
        profile = directory / "LoadSlot_0.json"
        require(profile.is_file(), "New characters must save a readable JSON profile")
        root = json.loads(profile.read_text(encoding="utf-8"))
        data = root["Data"]
        require(data["ElementOrbs"] == 1 and not profile.with_suffix(".sav").exists(), "Not a fresh JSON profile")
        data["ElementOrbs"] = 3
        data["PlayerName"] = "回营测试"
        profile.write_text(json.dumps(root, ensure_ascii=False, indent=2), encoding="utf-8")
        if alternate_editor:
            self.host.game_exe = None
        self.launch_solo("edited")
        p = self.host
        p.command("click", "CampQuests")
        self.checks["edited_balance"] = self.balance(p, 2, 3, False, 1)
        p.command("click", "QuestBack")
        initial = self.clear_and_suspend("first", 3)
        p.stop(through_camp=True)
        journal = directory / f"ExpeditionRun_{initial['expedition']}.json"
        point = json.loads(journal.read_text(encoding="utf-8"))["Data"]["Floor"]
        member = point["RuntimeState"]["Data"]["Members"][0]
        require(isinstance(member["Progress"]["Data"], dict), "Nested progress is not readable JSON")
        p.game_exe = packaged
        self.launch_solo("resume")
        p.command("click", "ExpeditionRecordButton")
        p.command("click", "ResumeExpedition")
        resumed = p.ready("resumed")
        require(resumed["expedition"] == initial["expedition"] and resumed["safe_room"] == self.checks["first"]["elite_room"],
                "The JSON safe point did not resume at the last cleared elite room")
        self.checks["resumed"] = resumed
        self.progress(p, 0, 0, 1, "未接取", 2)
        if alternate_editor:
            p.command("run_click", "AskToLeaveExpedition")
            p.command("run_click", "ConfirmLeaveExpedition")
            self.wait_camp()
            p.stop(through_camp=True)
            point = json.loads(journal.read_text(encoding="utf-8"))["Data"]["Floor"]
            # 再次离开后必须有打包版实际写出的新安全点，排除沿用旧编辑器存档的情况。
            revision = int(point["Revision"])
            require(revision > resumed["checkpoint_revision"], "Packaged game did not publish a new safe point")
            formations = point["Content"]["Formations"]
            require("Floor" in point["RuntimeState"]["Data"] and formations and all("Id" in row for row in formations),
                    "Packaged build emitted unstable property names")
            p.game_exe = None
            self.launch_solo("back_to_editor")
            p.command("click", "ExpeditionRecordButton")
            p.command("click", "ResumeExpedition")
            returned = p.ready("back_to_editor")
            require(all(returned[key] == resumed[key] for key in (
                "character", "expedition", "seed", "floor", "safe_room", "generation_digest"))
                and returned["world_run"] != resumed["world_run"] and returned["checkpoint_revision"] == revision,
                "Editor did not reload the packaged checkpoint")
            self.checks["back_to_editor"] = returned
            self.progress(p, 0, 0, 1, "未接取", 2)
        route = p.command("economy_route")["recovery"]
        self.extract(self.room(route, "Rest"))
        p.command("click", "CampQuests")
        self.checks["extracted"] = self.balance(p, 4, 4, False, 2)
        p.command("click", "QuestBack")
        p.stop(through_camp=True)
        saved = json.loads(profile.read_text(encoding="utf-8"))["Data"]
        require(saved["PlayerName"] == "回营测试" and saved["ElementOrbs"] == 4 and saved["QuestAccount"]["Marks"] == "4",
                "A normal transaction did not preserve the UTF-8 profile or committed rewards")
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--alternate-editor", action="store_true",
                        help="Round-trip one isolated save between the Development game and editor")
    parser.set_defaults(short=True, screenshots=False)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0:
        parser.error("Invalid run identifier or timeout")
    if args.alternate_editor and not args.game_exe:
        parser.error("--alternate-editor requires --game-exe")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = JsonProfile(folder, args)
    try:
        runner.verify(args.alternate_editor)
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("json-profile-validation.json")
    print(f"JSON profile, checkpoint and extraction passed in {folder}")


if __name__ == "__main__":
    main()
