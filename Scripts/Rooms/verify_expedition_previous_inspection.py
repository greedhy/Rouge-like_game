"""Validate a failed solo checkpoint, reject stale confirmation, and resume the previous room in a fresh game."""

import argparse
import json
import re
import time
from pathlib import Path
from uuid import UUID

from verify_expedition_guidance import text_box
from verify_expedition_recovery import reencoded_empty_labels, require
from verify_expedition_resume import ROOT, is_camp_menu
from verify_expedition_save_inspection import InspectionProbe


class PreviousInspection(InspectionProbe):
    RESTORE = "RestorePreviousSafeRoom"
    FEEDBACK = "ExpeditionRecordFeedback"

    def seed_run(self):
        """Create a new character and two real, successive checkpoints in the same game directory."""
        self.directory = self.folder / "User-host/Saved/SaveGames"
        if self.combat:
            self.start("seed", "host", floor_travel=True, expedition_build=True, economy=True)
        else:
            self.start_menu("seed")
        self.command("create_character", "PreviousQA", self.profession)
        self.wait("new Mage in camp", is_camp_menu)
        if self.combat:
            self.command("economy_chart", "1551627514")
            self.command("click", "CampCartographerButton")
            self.command("click", "ChartDepartureButton")
        else:
            self.command("click", "SinglePlayerButton")
        self.initial = self.ready("initial")
        if self.combat:
            # Produce two genuinely different checkpoints. Leave before a third save can hide the room transition.
            self.command("economy_move", "R01")
            waves = []
            until = time.monotonic() + self.timeout
            while len(waves) < 2 and time.monotonic() < until:
                wave = self.command("economy_wave", "R01")["recovery"]
                if wave["ready"]:
                    waves.append(wave["wave"])
            require(waves == [1, 2], "Expected exactly the two authored waves")
            self.wait("cleared R01", lambda s: s.get("run_exploring") and s.get("coins", 0) > 0)
            self.stop()
        else:
            self.command("run_click", "AskToLeaveExpedition")
            self.command("run_click", "ConfirmLeaveExpedition")
            self.wait("return to camp", is_camp_menu)
            self.stop(through_camp=True)

        self.profile = self.directory / "LoadSlot_0.json"
        self.journal = self.directory / f"ExpeditionRun_{UUID(self.initial['expedition']).hex.upper()}.json"
        self.backup = self.journal.with_suffix(".json.bak")
        for path in (self.profile, self.journal, self.backup):
            require(path.resolve(strict=True).is_relative_to(self.folder.resolve()), "Unexpected test save location")
        self.profile_bytes = self.profile.read_bytes()
        self.profile_stamp = self.profile.stat().st_mtime_ns
        require(UUID(json.loads(self.profile_bytes)["Data"]["CharacterId"]) == UUID(self.initial["character"]),
                "The test expedition did not belong to the new character")
        source = self.journal.read_bytes()
        original = json.loads(source)["Data"]
        previous, latest = original["PreviousSafePoint"], original["Floor"]
        self.revision = 4 if self.combat else 3
        require(not original["bRestoreFailed"] and int(previous["Revision"]) == self.revision - 2
                and int(latest["Revision"]) == self.revision - 1
                and previous["SafeRoom"] == self.initial["safe_room"] and previous["Number"] == latest["Number"]
                and json.loads(self.backup.read_bytes())["Data"]["Floor"] == previous,
                "Expected consecutive same-floor checkpoints from departure and return to camp")
        (self.folder / "intact-test-journal.json").write_bytes(source)
        self.previous = previous
        if self.combat:
            cleared = latest["RuntimeState"]["Data"]["Members"][0]["Economy"]
            earlier = previous["RuntimeState"]["Data"]["Members"][0]["Economy"]
            require(latest["SafeRoom"] == "R01" and previous["SafeRoom"] == "R00" and cleared["Balance"] > 0
                    and earlier["Balance"] == 0 and "R01" in cleared["ClearedRooms"] and not earlier["ClearedRooms"],
                    "Expected distinct rooms, wallets and clear history")
            self.report["checks"]["before_restore"] = {"room": latest["SafeRoom"], "coins": cleared["Balance"]}
        # Simulate a restore failure without damaging either checkpoint. A second variant changes only
        # the nested previous room, leaving its outside checkpoint header, run and revision untouched.
        failed = json.loads(source)
        failed["Data"]["bRestoreFailed"] = True
        self.reviewable = json.dumps(failed, ensure_ascii=False, indent=2).encode("utf-8")
        failed["Data"]["PreviousSafePoint"]["RuntimeState"]["Data"]["SafeRoom"] = "QA_WrongRoom"
        self.wrong_room = json.dumps(failed, ensure_ascii=False, indent=2).encode("utf-8")

    def check_profile(self):
        """The host journal may advance, but the permanent inventory, receipts and profile must not roll back."""
        require(self.profile.read_bytes() == self.profile_bytes and self.profile.stat().st_mtime_ns == self.profile_stamp,
                f"{self.role}: the original character profile or inventory was rewritten")

    def review(self, role, content, message):
        """Inspect before selecting any character, then open the same character's real camp record."""
        require(self.process.poll() == 0, "Expected the previous game process to have exited")
        self.journal.write_bytes(content)
        before = self.files()
        self.start_menu(role)
        self.inspect(before, "角色主档 · 可读取", "个人票据 · 房主", message)
        self.command("open_character")
        self.wait("original Mage in camp", lambda s: is_camp_menu(s)
                  and s.get("character") == self.initial["character"])
        self.command("click", "ExpeditionRecordButton")
        checks = self.report["checks"][role]
        checks["record"] = text_box(self, "ExpeditionRecordSummary")
        require(self.journal.read_bytes() == content, "Opening the record changed the journal")
        self.check_profile()
        return checks

    def reject_hidden(self):
        """The probe broadcasts a click only if the actual UMG button and its parents are visible and enabled."""
        before = self.files()
        self.send("click", self.RESTORE)
        result = self.wait("previous checkpoint unavailable", lambda s: s.get("last_id") == self.command_id)
        require(result.get("command_error") == "Button missing or disabled: " + self.RESTORE,
                "An unverified previous room was actionable")
        require(self.files() == before, "Rejected previous-room action altered a save")

    def ask(self):
        layout = self.command("layout_widgets", self.RESTORE)["recovery"]
        require(layout.get(self.RESTORE, {}).get("fits"), "Previous-room button is missing or clipped")
        before = self.files()
        self.command("click", self.RESTORE)
        prompt = text_box(self, self.FEEDBACK, "再次点击确认恢复")
        require(self.files() == before, "The first click committed a restore without confirmation")
        return prompt

    def stale(self, changed):
        """Simulate a different writer replacing only this test journal while confirmation is open."""
        self.journal.write_bytes(changed)
        before = self.files()
        self.command("click", self.RESTORE)
        warning = text_box(self, self.FEEDBACK, "可恢复的安全点已变化")
        require(self.files() == before, "Stale confirmation overwrote the changed journal or backup")
        return warning

    def verify(self):
        self.report["fixture"] = ("Fresh private Mage, two successive real checkpoints, simulated restore failure. "
                                  "Exercise read-only inspection, camp confirmation and cold reload.")
        self.report["combat"] = self.combat
        self.seed_run()
        bad = self.review("bad_previous", self.wrong_room, "无法核实上一安全点")
        bad["feedback"] = text_box(self, self.FEEDBACK, "无法核实上一安全点")
        require("恢复上一安全点" not in bad["slot0"], "The inspector advertised an unavailable restore")
        self.reject_hidden()
        self.stop()
        require(self.journal.read_bytes() == self.wrong_room, "The invalid previous room was committed on exit")
        bad["restore_unavailable"] = True

        swapped = self.review("changed_previous", self.reviewable, "恢复上一安全点")
        swapped["first_click"] = self.ask()
        swapped["changed_room"] = self.stale(self.wrong_room)
        self.reject_hidden()
        self.stop()

        valid = self.review("valid_previous", self.reviewable, "恢复上一安全点")
        valid["first_click"] = self.ask()
        # The candidate still decodes to exactly the same gameplay data. Only its file bytes changed.
        changed = self.reviewable + b"\n"
        valid["same_revision_changed_bytes"] = self.stale(changed)
        valid["fresh_confirmation"] = self.ask()
        valid["confirmation_image"] = self.capture("restore-confirmation.png")
        self.command("click", self.RESTORE)
        valid["success"] = text_box(self, self.FEEDBACK, "已恢复上一安全点")
        restored_bytes = self.journal.read_bytes()
        restored = json.loads(restored_bytes)["Data"]
        require(self.backup.read_bytes() == changed, "Backup did not preserve the exact last journal")
        require(not restored["bRestoreFailed"] and int(restored["PreviousSafePoint"]["Revision"]) == 0
                and int(restored["Floor"]["Revision"]) == self.revision, "Restore did not consume the candidate exactly once")
        expected = dict(self.previous, Revision=restored["Floor"]["Revision"], AbandonReturns={})
        # Standalone UE re-exports the empty FText on unused slots as INVTEXT(""). Accept only this
        # spelling change on empty rollback slots. Keep every real item's fields and the actual backup exact.
        reencoded = 0
        for member, inventory in self.previous["AbandonReturns"].items():
            actual = restored["Floor"]["AbandonReturns"][member]
            expected["AbandonReturns"][member], count = reencoded_empty_labels(inventory, actual)
            reencoded += count
        valid["reencoded_empty_slot_labels"] = reencoded
        require(restored["Floor"] == expected, "Published checkpoint differs from the original previous point")
        self.reject_hidden()
        self.check_profile()
        valid["revision"] = self.revision
        valid["preserved_revision"] = self.revision - 1
        self.stop()
        require(self.journal.read_bytes() == restored_bytes, "Exit wrote a second restore revision")

        if self.combat:
            self.start("restart", "host", floor_travel=True, expedition_build=True, economy=True)
        else:
            self.start_menu("restart")
        self.command("open_character")
        self.wait("camp after restore", lambda s: is_camp_menu(s)
                  and s.get("character") == self.initial["character"])
        self.command("click", "ExpeditionRecordButton")
        self.reject_hidden()
        self.command("click", "ResumeExpedition")
        resumed = self.ready("resumed")
        require(all(resumed[k] == self.initial[k] for k in
                    ("character", "expedition", "seed", "floor", "safe_room", "generation_digest"))
                and resumed["world_run"] != self.initial["world_run"] and resumed["checkpoint_revision"] == self.revision,
                "Cold resume did not use the restored revision of the original expedition")
        if self.combat:
            state = self.wait("restored wallet", lambda s: s.get("coins") == 0 and s.get("current_room") == "R00")
            self.report["checks"]["after_restore"] = {"room": state["current_room"], "coins": state["coins"]}
        self.stop()
        self.check_profile()
        self.report["checks"]["profile_and_inventory_unchanged"] = True
        self.report["passed"] = True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--combat", action="store_true", help="Roll back from cleared R01 to the pre-combat R00")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run) or args.timeout <= 0:
        parser.error("Use a fresh isolated run name and a positive timeout")
    exe = args.game_exe.resolve(strict=True) if args.game_exe else None
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    probe = PreviousInspection(folder, args.run, exe, args.rhi, args.timeout, "Mage")
    probe.combat = args.combat
    try:
        probe.verify()
    except Exception as error:
        probe.report["error"] = str(error)
        raise
    finally:
        probe.finish(write_report=False)
        (folder / "previous-inspection.json").write_text(
            json.dumps(probe.report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"Previous checkpoint inspection and recovery passed in {folder}")
