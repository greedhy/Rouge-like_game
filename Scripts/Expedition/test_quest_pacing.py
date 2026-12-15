"""Q4 offline reports must not interpret a replay, a purchase or a third successful run as a new quest."""

import copy
import json
import tempfile
import unittest
from pathlib import Path
from uuid import UUID

from quest_pacing import load_worksheet, summarize


def start():
    return {"CharacterId": str(UUID(int=1)), "PlayerName": "PrivateName", "Profession": "Mage",
            "InventoryGeneration": "0", "QuestAccount": {"Marks": "0", "SuccessfulRuns": 0, "bSupplyPermit": False},
            "InventoryExtractionReceipts": {}}


def expedition(before, number, mask, role="solo", event=0, outcome="Extracted"):
    result = copy.deepcopy(before)
    account = result["QuestAccount"]
    generation = result["InventoryGeneration"]
    result["InventoryGeneration"] = str(int(generation) + 1)
    result["InventoryExtractionReceipts"][str(UUID(int=number))] = {
        "BaselineGeneration": generation, "Outcome": outcome, "QuestMask": mask,
        "PendingTrophies": [], "ClaimedTrophyMask": 0,
        "EventReward": {"Id": "LostManifest" if event else "None", "Version": int(bool(event)), "Marks": event}}
    if mask or event:
        count = account["SuccessfulRuns"]
        account["SuccessfulRuns"] = min(3, count + 1)
        earned = sum(price for bit, price in ((1, 1), (2, 1), (4, 2), (8, 2)) if mask & bit)
        account["Marks"] = str(int(account["Marks"]) + earned + event + (3 if count == 2 else 0))
    return {"role": role, "before": before, "settled": result, "ready": copy.deepcopy(result)}


class QuestPacingTests(unittest.TestCase):
    def test_role_swap_milestone_and_one_purchase(self):
        first = expedition(start(), 1, 6, "guest")
        first.update(seen=2, accepted=1, first_item="Permit", build_room="1/R07", claims=0)
        first["ready"]["QuestAccount"].update(Marks="0", bSupplyPermit=True)
        first["ready"]["InventoryGeneration"] = "2"
        second = expedition(first["ready"], 2, 4, "host")
        second.update(seen=0, accepted=0, claims=2)
        third = expedition(second["ready"], 3, 2, event=2)
        fourth = expedition(third["ready"], 4, 4)
        result = summarize([first, second, third, fourth], "scripted")
        self.assertEqual([row["net"] for row in result["runs"]], [0, 2, 6, 2])
        self.assertEqual([row["milestone"] for row in result["runs"]], [0, 0, 3, 0])
        self.assertEqual(result["first_exchange"], 1)
        self.assertEqual(result["first_permit"], 1)
        self.assertIsNone(result["by_role"]["host"]["acceptance"])
        self.assertEqual(result["by_role"]["guest"]["acceptance"], 0.5)
        self.assertEqual(result["runs"][1]["claims"], 2)
        self.assertNotIn("PrivateName", json.dumps(result))
        self.assertNotIn(first["ready"]["CharacterId"], json.dumps(result))

    def test_wrong_player_replay_bad_credit_or_invalid_observation(self):
        row = expedition(start(), 1, 4)
        with self.assertRaises(ValueError):
            summarize([row, row], "scripted")
        for field, value in (("CharacterId", str(UUID(int=14))), ("InventoryGeneration", "0")):
            broken = copy.deepcopy(row)
            broken["settled"][field] = value
            with self.assertRaises(ValueError):
                summarize([broken], "scripted")
        broken = copy.deepcopy(row)
        broken["settled"]["QuestAccount"]["Marks"] = "3"
        with self.assertRaises(ValueError):
            summarize([broken], "natural")
        for invalid in (dict(accepted=1, seen=0), dict(accepted=1), dict(claims=-1), dict(role="unexpected"),
                        dict(first_item="Permit")):
            with self.assertRaises(ValueError):
                summarize([{**row, **invalid}], "natural")

    def test_loss_is_not_a_paid_run(self):
        row = expedition(start(), 1, 0, outcome="Abandoned")
        self.assertEqual(summarize([row], "natural")["runs"][0]["income"], 0)
        with self.assertRaises(ValueError):
            summarize([expedition(start(), 1, 2, outcome="Defeated")], "natural")

    def test_claim_is_monotone_and_bounded(self):
        row = expedition(start(), 1, 2)
        key = str(UUID(int=1))
        for phase in ("settled", "ready"):
            row[phase]["InventoryExtractionReceipts"][key]["PendingTrophies"] = ["Item:Sample"]
        row["ready"]["InventoryExtractionReceipts"][key]["ClaimedTrophyMask"] = 1
        self.assertEqual(summarize([row], "natural")["runs"][0]["income"], 1)
        row["settled"]["InventoryExtractionReceipts"][key]["ClaimedTrophyMask"] = 1
        for bad in (0, 2, -1, True):
            row["ready"]["InventoryExtractionReceipts"][key]["ClaimedTrophyMask"] = bad
            with self.assertRaises(ValueError):
                summarize([row], "natural")

    def test_relative_worksheet_is_read_only(self):
        row = expedition(start(), 1, 2, event=2)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            sheet = root / "record.json"
            for phase in ("before", "settled", "ready"):
                path = root / (phase + ".json")
                document = {"Format": "test_25d.SaveGame", "Version": 1,
                            "Class": "/Script/test_25d.LoadScreenSaveGame", "Data": row[phase]}
                path.write_text(json.dumps(document), encoding="utf-8")
                row[phase] = path.name
            sheet.write_text(json.dumps({"kind": "natural", "runs": [row]}), encoding="utf-8-sig")
            original = {p.name: p.read_bytes() for p in root.iterdir()}
            result = load_worksheet(sheet)
            self.assertEqual(result["runs"][0]["net"], 3)
            self.assertIsNone(result["by_role"]["solo"]["acceptance"])
            self.assertEqual(original, {p.name: p.read_bytes() for p in root.iterdir()})
            document["Class"] = "/Script/test_25d.ExpeditionJournal"
            path.write_text(json.dumps(document), encoding="utf-8")
            with self.assertRaises(ValueError):
                load_worksheet(sheet)


if __name__ == "__main__":
    unittest.main()
