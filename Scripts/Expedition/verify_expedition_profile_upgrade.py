"""Upgrade packaged GVAS profiles to JSON and verify backup rollback in isolated save directories."""

import argparse
import hashlib
import json
import re
import struct
import sys
from pathlib import Path
from uuid import UUID

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Rooms"))
from verify_expedition_resume import ROOT, ResumeProbe, is_camp_menu


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def guid_payload(identity):
    # UE 5.8 serializes FGuid as four little-endian uint32 fields.
    value = UUID(identity).int
    return struct.pack("<IIII", *(value >> shift & 0xFFFFFFFF for shift in (96, 64, 32, 0)))


def legacy_copy(profile, identity):
    """Clear only the proven CharacterId payload in a real UE 5.8 QA save."""
    marker = b"CharacterId\0"
    require(profile.startswith(b"GVAS") and profile.count(marker) == 1, "Unexpected profile format")
    start = profile.index(marker) + len(marker)
    payload = guid_payload(identity)
    require(profile.count(payload) == 1, "Expected one serialized character identity")
    offset = profile.index(payload)
    header = profile[start:offset]
    require(len(header) == 69 and b"StructProperty\0" in header and b"Guid\0" in header
            and b"/Script/CoreUObject\0" in header, "Unexpected CharacterId tag for this UE 5.8 profile")
    return profile[:offset] + bytes(len(payload)) + profile[offset + len(payload):]


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def document(raw, *classes):
    """Require an actual v1 JSON document of the expected kind, not just a file with a .json suffix."""
    root = json.loads(raw.decode("utf-8"))
    require(root["Format"] == "test_25d.SaveGame" and type(root["Version"]) is int and root["Version"] == 1
            and root["Class"] in classes and isinstance(root["Data"], dict), "Unexpected JSON save envelope")
    return root["Data"]


def character_data(raw, identity, profession):
    data = document(raw, "/Script/test_25d.LoadScreenSaveGame",
                    "/Game/BluePrints/Game/BP_LoadScreenSaveGame.BP_LoadScreenSaveGame_C")
    require(UUID(data["CharacterId"]) == UUID(identity) and data["Profession"] == profession
            and data["PlayerName"] == f"UpgradeQA_{profession}" and data["SaveSlotStatus"] == "Taken",
            "The JSON profile lost the character, profession, name or occupied slot")
    return data


def settled_profile(slot, source, identity, profession, expedition):
    """Verify the three durable commitments of exactly one abandoned solo run in a fresh profile."""
    require(slot.read_bytes() == source, "The candidate overwrote the original GVAS profile")
    character, run = UUID(identity), UUID(expedition)
    profile_bytes = slot.with_suffix(".json").read_bytes()
    ticket_bytes = slot.with_name(f"ExpeditionTicket_{character.hex.upper()}.json").read_bytes()
    journal_bytes = slot.with_name(f"ExpeditionRun_{run.hex.upper()}.json").read_bytes()
    profile = character_data(profile_bytes, identity, profession)
    receipts = profile["InventoryExtractionReceipts"]
    require(isinstance(receipts, dict) and len(receipts) == 1, "Expected one expedition receipt")
    key, receipt = next(iter(receipts.items()))
    require(UUID(key) == run and receipt["Outcome"] == "Abandoned" and receipt["bOfflineForfeit"] is False
            and receipt["BaselineGeneration"] == "0" and profile["InventoryGeneration"] == "1"
            and receipt["QuestMask"] == 0 and profile["QuestAccount"]["Marks"] == "0"
            and profile["QuestAccount"]["SuccessfulRuns"] == 0 and profile["ElementOrbs"] == 0,
            "Wrong expedition, duplicate settlement or unexpected abandonment rewards")
    ticket = document(ticket_bytes, "/Script/test_25d.ExpeditionMemberTicket")
    require(UUID(ticket["Character"]) == character and UUID(ticket["Expedition"]) == run
            and ticket["bHost"] is True and ticket["bClosed"] is True and ticket["bForfeited"] is False,
            "The original solo ticket did not close correctly")
    journal = document(journal_bytes, "/Script/test_25d.ExpeditionJournal")
    require(UUID(journal["Expedition"]) == run and journal["Outcome"] == "Abandoned"
            and journal["PartySize"] == len(journal["Members"]) == 1
            and UUID(journal["Members"][0]["Character"]) == character
            and journal["Members"][0]["InventoryGeneration"] == receipt["BaselineGeneration"]
            and journal["Members"][0]["bAcknowledged"] is True,
            "The host journal does not confirm the same decision for the selected character")
    return {"identity": identity, "expedition": expedition, "profession": profession,
            "outcome": receipt["Outcome"], "generation": profile["InventoryGeneration"],
            "receipt_count": len(receipts), "ticket_closed": ticket["bClosed"],
            "acknowledged": journal["Members"][0]["bAcknowledged"], "profile_sha256": sha256(profile_bytes),
            "ticket_sha256": sha256(ticket_bytes), "journal_sha256": sha256(journal_bytes)}


class ProfileTrial:
    def __init__(self, args, profession):
        self.args = args
        self.profession = profession
        self.probes = {}
        self.report = {"profession": profession, "passed": False, "checks": {}, "runs": {}}

    def stage(self, phase, executable, profile=None, user="solo"):
        run = f"{self.args.run}_{self.profession.lower()}_{phase}"
        folder = ROOT / "Saved/Rooms/Network" / run
        folder.mkdir()
        slot = folder / f"User-{user}/Saved/SaveGames/LoadSlot_0.sav"
        if profile is not None:
            slot.parent.mkdir(parents=True)
            slot.write_bytes(profile)
        probe = ResumeProbe(folder, run, executable, self.args.rhi, self.args.timeout, self.profession)
        self.probes[phase] = probe
        self.report["runs"][phase] = probe.report
        return probe, slot

    def open_profile(self, probe):
        probe.command("open_character")
        legacy = probe.game_exe == self.args.previous_exe
        state = probe.wait("existing character opens camp", lambda s: is_camp_menu(s, legacy=legacy))
        return state["character"]

    def return_to_camp(self, probe):
        probe.command("run_click", "AskToLeaveExpedition")
        probe.command("run_click", "ConfirmLeaveExpedition")
        legacy = probe.game_exe == self.args.previous_exe
        probe.wait("returned to camp", lambda s: is_camp_menu(s, legacy=legacy) and not s.get("busy"))

    def verify(self):
        checks = self.report["checks"]
        old, source_slot = self.stage("source", self.args.previous_exe)
        old.start("create")
        old.command("create_character", f"UpgradeQA_{self.profession}", self.profession)
        created = old.wait("previous build writes its real character", lambda s: is_camp_menu(s, legacy=True))
        previous_id = created["character"]
        old.stop(through_camp=True)
        source = source_slot.read_bytes()
        require(source.startswith(b"GVAS") and UUID(previous_id).int and not source_slot.with_suffix(".json").exists(),
                "Expected a newly created binary profile from the previous build")
        checks["previous_profile"] = {"identity": previous_id, "sha256": sha256(source)}
        old.report["passed"] = True

        # User-host enables the receipt feedback probe. The ordinary SinglePlayerButton still starts a solo run.
        candidate, current_slot = self.stage("current", self.args.game_exe, source, user="host")
        candidate.start("upgrade", "host")
        current_json = current_slot.with_suffix(".json")
        require(current_slot.read_bytes() == source and not current_json.exists(),
                "The candidate changed a previous profile during preview")
        require(self.open_profile(candidate) == previous_id and current_slot.read_bytes() == source
                and not current_json.exists(),
                "The candidate did not preserve the previous profile and identity")
        candidate.command("click", "SinglePlayerButton")
        initial = candidate.ready("first_safe_point")
        self.return_to_camp(candidate)
        candidate.stop(through_camp=True)
        candidate.start("continue", "host")
        require(self.open_profile(candidate) == previous_id, "Candidate changed the character after restart")
        candidate.command("click", "ExpeditionRecordButton")
        candidate.command("click", "ResumeExpedition")
        resumed = candidate.ready("restored_safe_point")
        keys = ("character", "expedition", "seed", "generation_digest", "floor", "safe_room")
        require(resumed["character"] == previous_id and all(resumed[key] == initial[key] for key in keys)
                and resumed["world_run"] != initial["world_run"]
                and resumed["checkpoint_revision"] >= initial["checkpoint_revision"],
                "The upgraded profile could not restore its committed expedition checkpoint")
        self.return_to_camp(candidate)
        require(current_slot.read_bytes() == source and not current_json.exists(),
                "Suspending or resuming wrote the character before the first settlement")
        checks["previous_profile_read_exactly"] = True
        checks["candidate_resumed_checkpoint"] = {key: resumed[key] for key in keys}

        # First permanent character write must preserve the original identity while finalizing this exact run.
        candidate.command("click", "ExpeditionRecordButton")
        candidate.command("click", "AbandonExpedition")
        candidate.command("click", "ConfirmAbandonExpedition")
        candidate.wait("confirmed abandonment", lambda s: "已保存本次远征决定" in s.get("receipt_feedback", ""))
        candidate.command("click", "BackFromRecord")
        candidate.stop(through_camp=True)
        committed = settled_profile(current_slot, source, previous_id, self.profession, resumed["expedition"])
        checks["first_json_settlement"] = committed
        candidate.start("replay", "host")
        require(self.open_profile(candidate) == previous_id, "The first JSON settlement changed the identity")
        candidate.command("click", "ExpeditionRecordButton")
        candidate.command("click", "ReconcileExpedition")
        candidate.wait("successful replay", lambda s: "个人结算已保存到当前角色" in s.get("receipt_feedback", ""))
        candidate.command("click", "BackFromRecord")
        candidate.stop(through_camp=True)
        replay = settled_profile(current_slot, source, previous_id, self.profession, resumed["expedition"])
        require(replay == committed, "Cold replay changed a committed profile, ticket or host journal")
        checks["replayed_json_settlement"] = replay
        candidate.report["passed"] = True

        identityless = legacy_copy(source, previous_id)
        migration, slot = self.stage("legacy", self.args.game_exe, identityless)
        json_slot = slot.with_suffix(".json")
        backup = slot.with_name(f"LegacyIdentity_LoadSlot_0_0_{hashlib.sha1(identityless).hexdigest().upper()}.sav")
        migration.start("first")
        require(slot.read_bytes() == identityless and not backup.exists() and not json_slot.exists(),
                "Opening the menu migrated the legacy profile")
        migrated_id = self.open_profile(migration)
        migrated = json_slot.read_bytes()
        require(UUID(migrated_id).int and UUID(migrated_id) != UUID(previous_id),
                "The candidate failed to allocate a new identity")
        character_data(migrated, migrated_id, self.profession)
        require(slot.read_bytes() == identityless, "JSON migration overwrote the original GVAS save")
        require(backup.is_file() and backup.read_bytes() == identityless, "The backup did not retain the original bytes")
        migration.stop(through_camp=True)
        migration.start("restart")
        require(self.open_profile(migration) == migrated_id and json_slot.read_bytes() == migrated
                and slot.read_bytes() == identityless
                and backup.read_bytes() == identityless, "Reopening repeated migration or modified the backup")
        migration.stop(through_camp=True)
        checks["migration"] = {"identity": migrated_id, "legacy_sha256": sha256(identityless),
                               "backup_sha256": sha256(backup.read_bytes()), "committed_sha256": sha256(migrated)}
        migration.report["passed"] = True

        # Install the verified raw backup as the primary slot of a separate previous-build profile.
        rollback, restored_slot = self.stage("rollback", self.args.previous_exe, backup.read_bytes())
        rollback.start("restore")
        require(restored_slot.read_bytes() == identityless, "The previous build altered the restored file during preview")
        rollback_id = self.open_profile(rollback)
        require(UUID(rollback_id).int and rollback_id != migrated_id, "Rollback did not load the restored profile independently")
        rollback.command("click", "SinglePlayerButton")
        entered = rollback.ready("entered_from_restored_backup")
        self.return_to_camp(rollback)
        rollback.stop(through_camp=True)
        require(backup.read_bytes() == identityless and slot.read_bytes() == identityless
                and json_slot.read_bytes() == migrated,
                "Previous build rollback changed the candidate's profile or backup")
        checks["rollback"] = {"restored_sha256": sha256(identityless), "identity": rollback_id,
                              "entry_room": entered["safe_room"], "candidate_unchanged": True}
        rollback.report["passed"] = True
        require(all(stage["passed"] for stage in self.report["runs"].values()), "An upgrade stage did not finish")
        self.report["passed"] = True

    def finish(self):
        for probe in self.probes.values():
            probe.finish(write_report=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--previous-exe", type=Path, required=True)
    parser.add_argument("--game-exe", type=Path, required=True)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=75)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,44}", args.run):
        parser.error("Invalid run identifier")
    args.game_exe = args.game_exe.resolve(strict=True)
    args.previous_exe = args.previous_exe.resolve(strict=True)
    if args.previous_exe == args.game_exe:
        parser.error("Use two separate packaged Development builds")

    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True)
    trials = []
    for profession in ("Mage", "Stander"):
        trial = ProfileTrial(args, profession)
        try:
            trial.verify()
        except Exception as error:
            trial.report["error"] = str(error)
            print(f"{profession}: {error}", flush=True)
        else:
            print(f"{profession}: passed", flush=True)
        finally:
            trial.finish()
            trials.append(trial.report)
    passed = all(trial["passed"] for trial in trials)
    (folder / "profile-upgrade.json").write_text(
        json.dumps({"passed": passed, "trials": trials}, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    if not passed:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
