"""Resume an isolated pre-event Q1 checkpoint, settle it, then find a branch on a new solo run."""
import argparse
import hashlib
import json
import re
import shutil
from pathlib import Path

from verify_expedition_quests_solo import SoloQuests
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


class EventUpgrade(SoloQuests):
    def verify_old_checkpoint(self, previous):
        source = ROOT / "Saved/Rooms/Network" / previous
        old = json.loads((source / "quest-solo-validation.json").read_text(encoding="utf-8"))["checks"]["first"]
        original = source / "User-host/Saved/SaveGames"
        copy = self.folder / "User-host/Saved/SaveGames"
        copy.mkdir(parents=True, exist_ok=False)
        names = ("LoadSlot_0", "ExpeditionCharacterKey_" + old["character"],
                 "ExpeditionTicket_" + old["character"], "ExpeditionRun_" + old["expedition"])
        require(all(re.fullmatch("[A-Fa-f0-9]{32}", old[key]) for key in ("character", "expedition")),
                "Invalid checkpoint keys")

        def digests(directory):
            return {name: hashlib.sha256((directory / (name + ".sav")).read_bytes()).hexdigest() for name in names}

        before = digests(original)
        for name in names:
            shutil.copyfile(original / (name + ".sav"), copy / (name + ".sav"))
        require(digests(copy) == before, "Fixture copy differs from source")
        self.report.update(mode="legacy_checkpoint", previous=previous,
                           fixture="Copy of an isolated saved expedition at an elite room before event support.")
        self.checks["source_hashes"] = before
        self.launch_solo("old")
        p = self.host
        p.command("click", "ExpeditionRecordButton")
        p.command("click", "ResumeExpedition")
        resumed = p.ready("restored")
        require(all(resumed[key] == old[key] for key in ("character", "expedition", "seed", "floor", "generation_digest"))
                and resumed["safe_room"] == old["elite_room"], "Old checkpoint did not resume exactly")
        self.checks["old_quest"] = self.progress(p, 0, 0, 1, "未接取", 2)
        route = p.command("economy_route")["recovery"]
        require(not route["event_offers"] and all(r["role"] != "Event" for r in route["event_rooms"]),
                "An existing chest changed into an event room")
        self.checks["preserved_floor"] = route
        self.extract(self.room(route, "Rest"))
        p.command("click", "CampQuests")
        self.checks["old_settlement"] = self.balance(p, 2, 1, False, 1)
        p.command("click", "QuestBack")
        p.command("click", "SinglePlayerButton")
        new = p.ready("post_upgrade")
        route = p.command("economy_route")["recovery"]
        require(new["expedition"] != old["expedition"] and route["event_offers"], "New run lacks event choices")
        board = next(r for r in route["event_rooms"] if r["role"] == "Event")
        self.go(board)
        p.wait("solo event choices", lambda s: s.get("can_interact") and any(s.get("event_offers", [])))
        p.command("run_click", "AcceptRoomEvent0")
        goal = route["event_offers"][0]["targets"][0]
        p.wait("solo personal navigation", lambda s: s.get("event_target") == goal)
        chest = next(r for r in route["route"] + route["event_rooms"] if r["id"] == goal)
        self.go(chest)
        p.wait("new personal chest", lambda s: s.get("can_interact") and s.get("chest_remaining", 0) > 0)
        p.command("interact_room")
        self.checks["new_quest"] = self.progress(p, 0, 1, 0, "未接取", 3)
        self.extract(self.room(route, "Rest"))
        p.command("click", "CampQuests")
        self.checks["new_settlement"] = self.balance(p, 5, 1, False, 2)
        p.command("click", "QuestBack")
        p.stop(through_camp=True)
        require(digests(original) == before, "The original fixture was modified")
        require(digests(copy) == before, "The candidate modified a legacy source file instead of migrating it")
        migrated = {}
        for name in (names[0], names[2], names[3]):
            document = json.loads((copy / (name + ".json")).read_text(encoding="utf-8"))
            require(document["Format"] == "test_25d.SaveGame" and document["Version"] == 1,
                    f"Missing JSON upgrade for {name}")
            migrated[name] = document["Data"]
        character = migrated[names[0]]
        require(character["CharacterId"].replace("-", "").upper() == old["character"].upper()
                and character["QuestAccount"]["Marks"] == "5", "Incorrect migrated identity or account")
        journal = migrated[names[3]]
        for field in ("Floor", "PreviousSafePoint"):
            members = journal[field]["RuntimeState"]["Data"]["Members"]
            progress = members[0]["Progress"]["Data"]
            require(len(members) == 1 and progress["CharacterId"] == character["CharacterId"],
                    f"Missing migrated member in {field}")
        self.checks["json_upgrade"] = {"legacy_unchanged": True, "documents": len(migrated), "nested_points": 2}
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--previous", required=True, help="Isolated Q1 run suspended after its first elite room")
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--timeout", type=int, default=115)
    parser.set_defaults(rhi="d3d11", short=True, screenshots=False)
    args = parser.parse_args()
    if not all(re.fullmatch(r"[A-Za-z0-9_]{1,64}", name) for name in (args.run, args.previous)):
        parser.error("Expected two isolated run names")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = EventUpgrade(folder, args)
    try:
        runner.verify_old_checkpoint(args.previous)
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("event-upgrade-validation.json")
    print(f"Preserved the pre-event checkpoint and completed a new contract in {folder}")


if __name__ == "__main__":
    main()
