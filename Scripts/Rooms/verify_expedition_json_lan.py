"""Q4: exchange LAN hosts without exchanging profiles, resume a checkpoint and recover an undelivered payout."""

import argparse
import json
import re
import sys
from pathlib import Path
from uuid import UUID

from verify_expedition_quests import QuestRun
from verify_expedition_recovery import ExpeditionRecovery, require, saved_receipt
from verify_expedition_resume import ROOT, is_camp_menu

sys.path.insert(0, str(ROOT / "Scripts"))
from Expedition.quest_pacing import summarize


def guid(value):
    """UE uses compact GUIDs in slot names. Allow either GUID spelling in the JSON values."""
    require(isinstance(value, str), "A persisted GUID must be a string")
    return UUID(value).hex.upper()


def int64(value):
    require(isinstance(value, str) and re.fullmatch(r"-?[0-9]+", value), "Expected a decimal int64 string")
    return int(value)


def read_slot(directory, name):
    """Read only fresh isolated slots. A .sav fallback would invalidate the cold-read assertions."""
    path = directory / (name + ".json")
    require(path.is_file() and not path.with_suffix(".sav").exists(), f"Expected a JSON-only slot at {path}")
    root = json.loads(path.read_text(encoding="utf-8-sig"))
    require(root["Format"] == "test_25d.SaveGame" and type(root["Version"]) is int
            and root["Version"] == 1 and isinstance(root["Class"], str) and root["Class"]
            and isinstance(root["Data"], dict), f"Malformed JSON envelope at {path}")
    return root["Data"]


class JsonLanRun(QuestRun):
    # EconomyRun's observe() samples the shop. The recovery assertions need the actual disk snapshot.
    observe = staticmethod(ExpeditionRecovery.observe)

    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.profiles = self.members
        # 按角色保留三阶段快照。交换房主只改变当局身份，报告只写统计数据。
        self.pacing = {p: [] for p in self.profiles}
        self.directories = {p: folder / f"User-{user}/Saved/SaveGames"
                            for p, user in zip(self.profiles, ("host", "guest"))}
        self.report.update(
            mode="swap_hosts_and_reconcile",
            pacing_scope="Scripted rest-room oath only. Claims count recovery clicks including replay.",
            fixture="User-host always owns Mage, User-guest always owns Stander. Stander hosts first. "
                    "Use actual lobby, rescue, shop, extraction and recovery UI. Script room movement and "
                    "lethal damage. On the second run insert one hammer and stop after the host decision, "
                    "before delivery. No save file edits. This is not a natural playtime sample.",
        )

    def launch_party(self, suffix, *, fresh=False, stander_host=False):
        # Launch by persistent user directory first. Only then assign the two lobby roles.
        self.members = self.profiles
        self.host, self.guest = self.members
        self.launch(suffix, fresh=fresh)
        if stander_host:
            self.host, self.guest = self.guest, self.host
            self.members = self.host, self.guest

    def character(self, probe):
        return guid(self.checks["characters"][probe.profession])

    def begin_sample(self):
        """Only new expeditions open a sample. Rejoining and restarting continue the same record."""
        for probe in self.members:
            self.pacing[probe].append({
                "role": "host" if probe is self.host else "guest",
                "before": read_slot(self.directories[probe], "LoadSlot_0"),
                "claims": 0,
            })

    def reconcile(self, probe):
        probe.command("click", "ReconcileExpedition")
        self.pacing[probe][-1]["claims"] += 1

    def inspect_party(self, name, expedition, *, closed):
        """Cross-check the host journal against both tickets and the personal resident records."""
        run = guid(expedition)
        journal_name = "ExpeditionRun_" + run
        journal = read_slot(self.directories[self.host], journal_name)
        require(not (self.directories[self.guest] / (journal_name + ".json")).exists(),
                "The guest acquired a copy of the host's authoritative journal")
        rows = {guid(row["Character"]): row for row in journal["Members"]}
        require(guid(journal["Expedition"]) == run and journal["PartySize"] == len(journal["Members"]) == 2
                and set(rows) == {self.character(p) for p in self.members}, "Journal participant mismatch")
        floor = journal["Floor"]
        require(int64(floor["Revision"]) > 0 and isinstance(floor["AbandonReturns"], dict)
                and {guid(key) for key in floor["AbandonReturns"]} == rows.keys(),
                "Unreadable floor revision or inventory map")
        checkpoint = floor["RuntimeState"]["Data"]
        snapshots = {guid(row["Character"]): row for row in checkpoint["Members"]}
        require(guid(checkpoint["Expedition"]) == run and checkpoint["SafeRoom"] == floor["SafeRoom"]
                and len(checkpoint["Members"]) == 2 and snapshots.keys() == rows.keys(),
                "Nested checkpoint does not match the host journal")
        for probe in self.members:
            directory = self.directories[probe]
            character = self.character(probe)
            snapshot = snapshots[character]
            require(guid(snapshot["Progress"]["Data"]["CharacterId"]) == character and snapshot["Quests"]["bElite"]
                    and snapshot["Quests"]["bChest"] is (probe is self.guest),
                    f"{probe.profession} lost personal quest progress in the nested checkpoint")
            ticket = read_slot(directory, "ExpeditionTicket_" + character)
            require(guid(ticket["Character"]) == character and guid(ticket["Expedition"]) == run
                    and ticket["bHost"] is (probe is self.host) and ticket["bClosed"] is closed,
                    f"{probe.profession} ticket has the wrong owner, run, role or state")
            camp = read_slot(directory, "ExpeditionCamp_" + character)
            require(guid(camp["CharacterId"]) == character and isinstance(camp["RescueOrigins"], dict)
                    and guid(camp["RescueOrigins"]["Cartographer"]) == self.checks["first_run"],
                    f"{probe.profession} lost the original rescue after changing roles")
            require(rows[character]["bAcknowledged"] is closed, f"{probe.profession} journal ACK mismatch")
        self.checks[name] = {"host": self.host.profession, "expedition": run, "closed": closed,
                             "safe_room": floor["SafeRoom"], "revision": floor["Revision"]}
        return rows

    def profile(self, probe, marks, orbs, permit, runs):
        data = read_slot(self.directories[probe], "LoadSlot_0")
        account = data["QuestAccount"]
        receipts = data["InventoryExtractionReceipts"]
        require(guid(data["CharacterId"]) == self.character(probe) and int64(data["InventoryGeneration"]) > 0
                and int64(account["Marks"]) == marks and data["ElementOrbs"] == orbs
                and account["bSupplyPermit"] is permit and account["SuccessfulRuns"] == runs
                and isinstance(data["CampVault"], list) and isinstance(receipts, dict),
                f"Wrong saved inventory or account for {probe.profession}")
        # Quest protocol bits: 2 = chest, 4 = elite. Only the guest opens a chest in each run.
        expected = {self.checks["first_run"]: 6 if probe.profession == "Mage" else 4}
        if runs == 2:
            expected[self.checks["second_run"]] = 6 if probe.profession == "Stander" else 4
        require(len(receipts) == runs and {guid(k): v["QuestMask"] for k, v in receipts.items()} == expected,
                f"{probe.profession} received the other player's quest or a duplicate payout")
        return data

    def earn_rewards(self, first):
        layout = self.host.command("economy_route")["recovery"]
        if first:
            self.clear_room(layout, self.room(layout, "Combat"))
            self.action(self.guest, "找回绘图师")
            self.guest.command("run_click", "ResidentQuest")
            for probe in self.members:
                self.action(probe, "帮助在场队友")
        self.go(self.room(layout, "Treasure"))
        self.guest.wait("guest chest available", lambda s: s.get("can_interact") and s.get("chest_remaining", 0) > 0)
        self.guest.command("interact_room")
        self.guest.wait("guest collected the chest", lambda s: s.get("chest_remaining") == 0)
        self.clear_room(layout, self.room(layout, "Elite"))
        rest = self.room(layout, "Rest")
        self.go(rest)
        summaries = {}
        for probe in self.members:
            summaries[probe.profession] = self.progress(
                probe, int(first), int(probe is self.guest), 1, "未接取", 2 + int(probe is self.guest))
            probe.wait("earned one new orb", lambda s: s.get("orbs") == (1 if first else 2))
            probe.wait("oath available at rest", lambda s: s.get("can_accept_quest"))
        if first:
            # Moving to the service alone does not set the safe point. Signing there does.
            self.guest.command("run_click", "AcceptGuardianQuest")
            summaries[self.guest.profession] = self.progress(self.guest, 1, 1, 1, "已接取", 3)
        for probe in self.members:
            self.pacing[probe][-1].update(seen=1, accepted=int("守关誓约 已接取" in summaries[probe.profession]))
        self.floors.append({"host": self.host.profession, "seed": layout["seed"], "rest": rest["id"],
                            "scripted_oath_offers": len(self.members), "personal_objectives": summaries,
                            "scripted_oaths_accepted": sum("守关誓约 已接取" in s for s in summaries.values())})
        return rest

    def first_expedition(self):
        self.launch_party("first", fresh=True, stander_host=True)
        self.begin_sample()
        original = self.open_expedition()
        self.checks["first_run"] = guid(original["expedition"])
        rest = self.earn_rewards(first=True)
        self.return_party()
        self.inspect_party("suspended", original["expedition"], closed=False)
        require(self.checks["suspended"]["safe_room"] == rest["id"], "Journal missed the most recent checkpoint")

        self.launch_party("resume", stander_host=True)
        resumed = self.open_expedition(resume=True)
        require(all(original[key] == resumed[key] for key in ("expedition", "seed", "generation_digest", "floor"))
                and resumed["world_run"] != original["world_run"] and resumed["safe_room"] == rest["id"],
                "Cold LAN resume did not reconstruct the same floor at the rest room")
        self.progress(self.host, 1, 0, 1, "未接取", 2)
        self.progress(self.guest, 1, 1, 1, "已接取", 3)
        self.guest.wait("guest resumed in the rest room", lambda s: s.get("current_room") == rest["id"])
        self.extract(rest)
        balances = self.checks["first_camp"] = {}
        for probe in self.members:
            probe.command("click", "CampQuests")
            balances[probe.profession] = self.balance(probe, 2 + int(probe is self.guest), 1, False, 1)
            sample = self.pacing[probe][-1]
            sample["settled"] = read_slot(self.directories[probe], "LoadSlot_0")
            if probe is self.guest:
                probe.command("click", "QuestPermit")
                probe.command("click", "QuestConfirm")
                self.checks["mage_after_permit"] = self.balance(probe, 0, 1, True, 1)
                sample["first_item"] = "Permit"
            probe.command("click", "QuestBack")
            probe.stop(through_camp=True)
            sample["ready"] = read_slot(self.directories[probe], "LoadSlot_0")
        self.inspect_party("first_extracted", original["expedition"], closed=True)
        self.profile(self.host, 2, 1, False, 1)
        self.profile(self.guest, 0, 1, True, 1)

    def interrupt_second_expedition(self):
        self.launch_party("swapped")
        self.begin_sample()
        for probe in self.members:
            probe.command("click", "CampQuests")
            self.balance(probe, 0 if probe is self.host else 2, 1, probe is self.host, 1)
            probe.command("click", "QuestBack")
        second = self.open_expedition()
        self.checks["second_run"] = guid(second["expedition"])
        require(self.checks["first_run"] != self.checks["second_run"], "A completed expedition ID was reused")
        self.earn_rewards(first=False)
        staged = self.host.command("stage_payout", "Quest")["recovery"]
        require(guid(staged["expedition"]) == self.checks["second_run"]
                and guid(staged["guest"]) == self.character(self.guest), "Payout was addressed to another profile")
        self.return_party()
        rows = self.inspect_party("undelivered", staged["expedition"], closed=False)
        for probe in self.members:
            row = rows[self.character(probe)]
            require(row["QuestMask"] == (4 if probe is self.host else 6) and row["ReturnedOrbs"] == 2,
                    "Host decision omitted the actual quest or rune progress")
        self.profile(self.host, 0, 1, True, 1)
        self.profile(self.guest, 2, 1, False, 1)
        return staged

    def recover(self, staged):
        self.launch_party("claim")
        self.host.command("click", "ExpeditionRecordButton")
        self.reconcile(self.host)
        self.host.command("click", "BackFromRecord")
        self.pacing[self.host][-1]["settled"] = self.profile(self.host, 2, 2, True, 2)
        self.lobby()
        self.guest.command("click", "LobbyExpeditionRecordButton")
        self.reconcile(self.guest)
        self.guest.wait("delivery acknowledged", lambda s: s.get("receipt_confirmed"))
        claimed = self.observe(self.guest)
        require(claimed["ticket_closed"] and claimed["saved_count"] == 1
                and claimed["saved_instance"] == staged["instance"], "Guest did not receive the exact item")
        before = self.profile(self.guest, 5, 2, False, 2)
        self.pacing[self.guest][-1]["settled"] = before
        self.reconcile(self.guest)
        self.guest.wait("replay acknowledged", lambda s: s.get("receipt_confirmed"))
        require(self.profile(self.guest, 5, 2, False, 2) == before and self.observe(self.guest) == claimed,
                "Replay modified the guest's character or granted another reward")
        require(self.observe(self.host)["saved_count"] == 0, "Guest loot appeared on the host")
        self.guest.command("click", "BackFromRecord")
        self.guest.command("click", "LeaveRoomButton")
        self.guest.wait("back in camp", is_camp_menu)
        self.guest.stop(through_camp=True)
        self.host.stop()
        self.inspect_party("reconciled", staged["expedition"], closed=True)
        self.checks["guest_receipt_after_replay"] = saved_receipt(claimed)

    def verify(self):
        self.first_expedition()
        staged = self.interrupt_second_expedition()
        self.recover(staged)
        self.launch_party("readback")
        for probe in self.members:
            probe.command("click", "CampQuests")
            self.checks[f"{probe.profession}_cold_balance"] = self.balance(
                probe, 2 if probe is self.host else 5, 2, probe is self.host, 2)
            probe.command("click", "QuestBack")
            self.pacing[probe][-1]["ready"] = read_slot(self.directories[probe], "LoadSlot_0")
        pacing = self.checks["pacing"] = {p.profession: summarize(self.pacing[p], "scripted") for p in self.profiles}
        for profession, expected in (("Mage", [0, 2]), ("Stander", [2, 3])):
            require([row["net"] for row in pacing[profession]["runs"]] == expected,
                    f"Unexpected mark income after purchases and recovery for {profession}")
        self.host.stop(through_camp=True)
        require(saved_receipt(self.observe(self.guest)) == self.checks["guest_receipt_after_replay"],
                "Cold reopen changed the guest payout")
        self.guest.command("click", "SinglePlayerButton")
        self.ready(self.guest, 0, 1)
        self.guest.command("equip_recovery_weapon")
        self.checks["solo_equipped"] = self.await_observation(
            self.guest, "Solo could not equip the LAN reward",
            lambda s: s.get("working_equipped") and s.get("working_count") == 1
            and s.get("working_instance") == staged["instance"])
        self.guest.stop()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--game-exe", type=Path)
    parser.set_defaults(short=True)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0:
        parser.error("Invalid run identifier or timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = JsonLanRun(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("json-lan-validation.json")
    print(f"JSON LAN recovery, role swap and solo readback passed in {folder}")


if __name__ == "__main__":
    main()
