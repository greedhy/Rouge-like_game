"""Create and verify isolated personal camp snapshots through the real solo or LAN camp UI."""

import argparse
import base64
import hashlib
import re
from pathlib import Path

from verify_expedition_guidance import text_box
from verify_expedition_json_lan import guid, int64, read_slot
from verify_expedition_quests_solo import SoloQuests
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT, is_camp_menu


def fingerprint(directory, *, sources_only=False):
    """Read-only UI actions must not even rewrite identical bytes or rotate an older JSON backup."""
    files = {}
    for path in directory.iterdir():
        if sources_only and path.name.startswith("CampSnapshot_"):
            continue
        info = path.stat()
        # Credentials stay local. Check for changes in size and timestamp without reading the key.
        digest = hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() and ".json" in path.name else None
        files[path.name] = (info.st_size, info.st_mtime_ns, digest)
    return files


class CampSnapshotRun(SoloQuests):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.lan = args.lan
        if self.lan:
            self.members = self.host, self.guest
        if args.compact:
            for probe in self.members:
                probe.viewport_size = (1366, 768)
                probe.layout_scale = 1.25
        self.directories = {p: folder / f"User-{user}/Saved/SaveGames"
                            for p, user in zip(self.members, ("host", "guest"))}
        self.characters = {}
        self.paths = {}
        self.report.update(mode="lan" if self.lan else "solo", compact=args.compact, fixture=(
            "Fresh, independent profiles. Use route movement and wave damage fixtures. Rescue the cartographer, "
            "extract, trade marks and verify snapshots using the game UI. Only the synthetic snapshot is "
            "intentionally damaged. Snapshot actions may never change profiles, tickets, camp, journals or keys."
        ))

    def enter_camp(self, label, *, fresh=False):
        if self.lan:
            self.launch(label, fresh=fresh)
        else:
            self.launch_solo(label, fresh=fresh)
        self.wait_camp()
        for probe in self.members:
            directory = self.directories[probe]
            require(directory.resolve(strict=True).is_relative_to(self.folder.resolve()), "Unexpected save directory")
            character = guid(probe.read_state()["character"])
            require(self.characters.setdefault(probe, character) == character, "A different character was reopened")
            self.paths[probe] = directory / f"CampSnapshot_{character}.json"
        require(len(set(self.characters.values())) == len(self.members), "Two users shared a character")

    def inspect_bundle(self, probe, expedition):
        """Compare every component byte with the selected character's actual committed source."""
        directory = self.directories[probe]
        character = self.characters[probe]
        require(list(directory.glob("CampSnapshot_*.json")) == [self.paths[probe]],
                "The isolated user should have exactly one snapshot for their own character")
        data = read_slot(directory, self.paths[probe].stem)
        profile = read_slot(directory, "LoadSlot_0")
        generation = int64(profile["InventoryGeneration"])
        require(data["FormatVersion"] == 1 and guid(data["Character"]) == character == guid(profile["CharacterId"])
                and int64(data["InventoryGeneration"]) == generation, "Snapshot identity or generation mismatch")
        receipts = sorted(guid(value) for value in data["Receipts"])
        require(receipts == sorted(guid(key) for key in profile["InventoryExtractionReceipts"])
                == ([expedition] if expedition else []), "Wrong extraction receipts or duplicate payment")
        expected = {"Profile": directory / "LoadSlot_0.json"}
        if expedition:
            expected["Camp"] = directory / f"ExpeditionCamp_{character}.json"
            expected["Ticket"] = directory / f"ExpeditionTicket_{character}.json"
            ticket = read_slot(directory, expected["Ticket"].stem)
            camp = read_slot(directory, expected["Camp"].stem)
            require(ticket["bClosed"] and ticket["bHost"] == (probe is self.host)
                    and guid(ticket["Character"]) == guid(camp["CharacterId"]) == character
                    and guid(ticket["Expedition"]) == guid(camp["RescueOrigins"]["Cartographer"]) == expedition,
                    "Wrong ticket owner, settlement state or cartographer origin")
            journal = directory / f"ExpeditionRun_{expedition}.json"
            if probe is self.host:
                expected["HostJournal"] = journal
                record = read_slot(directory, journal.stem)
                require(record["Outcome"] == "Extracted" and guid(record["Expedition"]) == expedition
                        and all(m["bAcknowledged"] for m in record["Members"])
                        and {guid(m["Character"]) for m in record["Members"]} == set(self.characters.values()),
                        "A host snapshot must capture the settled journal for this party")
            else:
                require(not journal.exists(), "The guest received the host's authoritative journal")

        roles = [item["Role"] for item in data["Files"]]
        require(roles == ["Profile", "Camp", "Ticket", "HostJournal", "LegacyClaim"],
                f"Missing, extra or duplicate file role: {roles}")
        sizes = {}
        for item in data["Files"]:
            role = item["Role"]
            require(item["bPresent"] is (role in expected), f"Wrong presence for {role} in {probe.role}")
            if role not in expected:
                require(int(item["Size"]) == 0 and not item["Bytes"] and not item["Digest"],
                        f"Unexpected payload retained for absent {role}")
                continue
            raw = base64.b64decode(item["Bytes"], validate=True)
            require(len(raw) == int(item["Size"]) > 0 and raw == expected[role].read_bytes()
                    and re.fullmatch("[a-fA-F0-9]{64}", item["Digest"]),
                    f"{probe.role}: {role} differs from its own source or has invalid metadata")
            sizes[role] = len(raw)
        return {"character": character, "generation": generation, "receipts": receipts, "file_sizes": sizes,
                "sha256": hashlib.sha256(self.paths[probe].read_bytes()).hexdigest()}

    def click(self, probe, button, *phrases, writing=False):
        directory = self.directories[probe]
        before = fingerprint(directory, sources_only=writing)
        probe.command("click", button)
        message = text_box(probe, "CampSnapshotFeedback", *phrases)
        require(fingerprint(directory, sources_only=writing) == before,
                f"{probe.role}: {button} modified protected files: {message}")
        return message

    def open_page(self, probe):
        """Make sure both choices and the exit are visible even at the smaller test resolution."""
        probe.command("click", "CampSnapshotButton")
        buttons = ("CreateCampSnapshot", "VerifyCampSnapshot", "ReturnFromCampSnapshot")
        layout = probe.command("layout_widgets", ",".join(buttons))["recovery"]
        require(all(layout.get(name, {}).get("fits") for name in buttons),
                f"{probe.role}: missing or clipped snapshot action: {layout}")
        self.checks.setdefault(f"{probe.profession}_layout", layout)
        return text_box(probe, "CampSnapshotFeedback", "远征")

    def publish(self, probe, label, expedition=None):
        path = self.paths[probe]
        previous = path.read_bytes() if path.exists() else None
        evidence = self.checks[f"{probe.profession}_{label}"] = {}
        evidence["created"] = self.click(probe, "CreateCampSnapshot", "已创建营地快照", writing=True)
        evidence["manifest"] = self.inspect_bundle(probe, expedition)
        backup = path.with_suffix(".json.bak")
        require((backup.read_bytes() == previous if previous else not backup.exists())
                and not path.with_suffix(".json.pending").exists(), "Incorrect backup rotation or abandoned write")
        evidence["repeat"] = self.click(probe, "CreateCampSnapshot", "快照已是最新")
        evidence["verified"] = self.click(probe, "VerifyCampSnapshot", "核验通过")

    def return_home(self, probe):
        probe.command("click", "ReturnFromCampSnapshot")
        probe.wait("back at camp", is_camp_menu)

    def expedition(self):
        """A rescue creates a real resident file. One elite awards exactly enough marks for a later trade."""
        if self.lan:
            initial = self.open_expedition()
        else:
            self.host.command("click", "SinglePlayerButton")
            initial = self.host.ready("snapshot_departure")
        layout = self.host.command("economy_route")["recovery"]
        self.floors.append(layout)
        self.clear_room(layout, self.room(layout, "Combat"))
        rescuer = self.members[-1]
        self.action(rescuer, "找回绘图师")
        rescuer.command("run_click", "ResidentQuest")
        for probe in self.members:
            self.action(probe, "帮助在场队友")
        elite = self.room(layout, "Elite")
        self.clear_room(layout, elite)
        if not self.lan:
            self.host.command("run_click", "AskToLeaveExpedition")
            self.host.command("run_click", "ConfirmLeaveExpedition")
            self.wait_camp()
            hint = self.open_page(self.host)
            self.checks["open_ticket_refused"] = self.click(self.host, "CreateCampSnapshot", "远征")
            require(self.checks["open_ticket_refused"] != hint, "Active run rejection did not update the page")
            self.return_home(self.host)
            self.host.command("click", "ExpeditionRecordButton")
            self.host.command("click", "ResumeExpedition")
            resumed = self.host.ready("snapshot_resume")
            require(resumed["expedition"] == initial["expedition"] and resumed["safe_room"] == elite["id"]
                    and resumed["world_run"] != initial["world_run"], "Refused snapshot changed solo resume")
        self.extract(self.room(layout, "Rest"))
        return guid(initial["expedition"])

    def exchange(self, expedition):
        """Change the live profile with a normal trade and refuse one replacement of the old snapshot."""
        player = self.host
        player.command("click", "CampQuests")
        self.checks["before_trade"] = self.balance(player, 2, 1, False, 1)
        player.command("click", "QuestOrb")
        player.command("click", "QuestConfirm")
        self.checks["after_trade"] = self.balance(player, 0, 2, False, 1)
        player.command("click", "QuestBack")
        self.open_page(player)
        self.checks["outdated"] = self.click(player, "VerifyCampSnapshot", "当前进度已变化")
        pending = self.paths[player].with_suffix(".json.pending")
        pending.mkdir()
        try:
            self.checks["refused_replace"] = self.click(player, "CreateCampSnapshot", "暂存")
        finally:
            pending.rmdir()
        self.publish(player, "traded", expedition)
        self.return_home(player)

    def damaged(self, probe):
        """Truncate this fixture's snapshot only. A valid previous snapshot must not mask the damage."""
        path = self.paths[probe]
        require(path.resolve(strict=True).parent == self.directories[probe].resolve()
                and path.with_suffix(".json.bak").is_file(), "Missing isolated snapshot and previous version")
        original = path.read_bytes()
        try:
            path.write_bytes(original[:len(original) // 2])
            self.checks["damaged_refused"] = self.click(probe, "VerifyCampSnapshot", "快照", "损坏")
            self.checks["damaged_not_replaced"] = self.click(probe, "CreateCampSnapshot", "快照", "损坏")
        finally:
            path.write_bytes(original)
        self.checks["rechecked_fixture"] = self.click(probe, "VerifyCampSnapshot", "核验通过")

    def verify(self):
        self.enter_camp("first", fresh=True)
        self.capture("camp-snapshot-entry")
        for probe in self.members:
            layout = probe.command("layout_widgets", "CampSnapshotButton")["recovery"]
            require(layout.get("CampSnapshotButton", {}).get("fits"),
                    f"{probe.role}: snapshot entry clipped on the camp page: {layout}")
            self.checks[probe.profession + "_entry"] = layout["CampSnapshotButton"]
            self.open_page(probe)
            self.checks[f"{probe.profession}_no_snapshot"] = self.click(probe, "VerifyCampSnapshot", "还没有营地快照")
            self.publish(probe, "new")
            self.return_home(probe)
        expedition = self.expedition()
        for probe in self.members:
            self.open_page(probe)
            self.publish(probe, "settled", expedition)
            self.return_home(probe)
        if not self.lan:
            self.exchange(expedition)
        for probe in reversed(self.members):
            probe.stop(through_camp=True)
        self.enter_camp("cold")
        for probe in self.members:
            self.open_page(probe)
            label = "settled" if self.lan else "traded"
            expected = self.checks[f"{probe.profession}_{label}"]["manifest"]
            require(self.inspect_bundle(probe, expedition) == expected, "Cold restart changed snapshot or sources")
            self.checks[f"{probe.profession}_cold"] = self.click(probe, "VerifyCampSnapshot", "核验通过")
            if probe is self.host:
                self.capture("camp-snapshot")
                self.damaged(probe)
            self.return_home(probe)
        for probe in reversed(self.members):
            probe.stop(through_camp=True)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path, help="Development archive executable")
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--lan", action="store_true", help="Extract as two players and verify each personal bundle")
    parser.add_argument("--compact", action="store_true", help="Exercise the camp at 1366 x 768 and 125%% UI scale")
    parser.add_argument("--screenshots", action="store_true", help="Capture the verified host snapshot page")
    parser.set_defaults(short=True)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run) or args.timeout <= 0:
        parser.error("Use a fresh isolated run name and a positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    trial = CampSnapshotRun(folder, args)
    try:
        trial.verify()
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("camp-snapshot.json")
    print(f"Camp snapshot checks passed in {folder}")


if __name__ == "__main__":
    main()
