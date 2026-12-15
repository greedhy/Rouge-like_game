"""Refuse three personal quest saves in isolated LAN play, then cold-resume and settle both characters."""

import argparse
import hashlib
import json
import re
from pathlib import Path
from uuid import UUID

from verify_expedition_autosave import AutosaveRun
from verify_expedition_quest_events import BranchEvents
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


class QuestAutosave(BranchEvents):
    # Share the autosave HUD, retry and journal checks without its merchant chart or solo launch options.
    checkpoint = AutosaveRun.checkpoint
    notice = AutosaveRun.notice
    published = AutosaveRun.published
    disabled = staticmethod(AutosaveRun.disabled)

    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.report.update(mode="lan_quest_autosave", fixture=(
            "Fresh independent profiles. Use the economy fixture only for the chart, movement and boss damage. "
            "Block the host journal's .json.pending during guest contract acceptance, guest chest delivery "
            "and host oath signing. Retry via the HUD, reopen without a camp save, extract and cold-read both shops."
        ))

    def retry_service(self, label, room, action):
        """The action runs once. A failed retry may only retry publication of that same checkpoint."""
        original = self.journal.read_bytes()
        before = self.checkpoint()
        evidence = self.checks[label] = {
            "before": int(before["Revision"]), "old_room": before["SafeRoom"],
            "old_sha256": hashlib.sha256(original).hexdigest(),
        }
        pending = self.journal.with_suffix(".json.pending")
        pending.mkdir()
        try:
            evidence["applied_before_retry"] = action()
            for attempt in ("refusal", "blocked_retry"):
                if attempt == "blocked_retry":
                    self.host.command("run_click", "RetryExpeditionSave")
                notices = evidence[attempt] = {}
                for probe in self.members:
                    notices[probe.profession] = self.notice(probe, True, "房间操作后")
                    probe.wait("room service frozen until publication", lambda s:
                               s.get("run_exploring") and s.get("current_room") == room["id"]
                               and not s.get("can_interact") and not s.get("can_accept_quest")
                               and not any(s.get("event_offers", [])))
                require("暂存文件" in notices[self.host.profession], f"{label}: wrong failure cause: {notices}")
                self.disabled(self.guest, "RetryExpeditionSave")
                require(self.journal.read_bytes() == original, f"{label}: {attempt} changed committed bytes")
        finally:
            pending.rmdir()
        self.host.command("run_click", "RetryExpeditionSave")
        point = self.published(before, room["id"])
        self.notice(self.guest, False)
        evidence.update(after=int(point["Revision"]), new_room=point["SafeRoom"],
                        new_sha256=hashlib.sha256(self.journal.read_bytes()).hexdigest())
        return point

    def verify_members(self, point, *, delivered=False, signed=False):
        """Match by persistent character GUID. Verify the contract, physical loot and personal chest together."""
        state = point["RuntimeState"]["Data"]
        rows = {UUID(row["Character"]): row for row in state["Members"]}
        require(len(state["Members"]) == 2 and set(rows) == set(self.characters.values()), "Wrong checkpoint party")
        chest = self.target("LostManifest")["id"]
        stock = state["Treasure"][chest]
        for player, character in self.characters.items():
            row = rows[character]
            guest = player is self.guest
            quests = row["Quests"]
            event = quests["Event"]
            require(quests["SignedFloor"] == int(signed and not guest) and not quests["bGuardian"]
                    and quests["bChest"] == (guest and delivered) and not quests["Roads"] and not quests["bElite"],
                    f"{player.role}: unexpected quest credit {quests}")
            if guest:
                require(event["Floor"] == 1 and event["Source"] == self.event["id"]
                        and event["Contract"]["Targets"] == [chest] and not event["bMissed"]
                        and event["Contract"]["Reward"] == {"Id": "LostManifest", "Version": 1, "Marks": 2}
                        and event["Completed"] == int(delivered), f"Wrong personal contract: {event}")
            else:
                require(event["Floor"] == 0 and not event["Completed"], "Host inherited guest's contract")
            record = row["Economy"]["Chests"].get(chest)
            count = sum(slot["Quantity"] for slot in row["Inventory"]["Slots"]
                        if slot["ItemDefinitionId"] == stock["ItemId"])
            if guest and delivered:
                require(record and record["ItemId"] == stock["ItemId"] and record["Remaining"] == 0
                        and count == record["Quantity"] == stock["Quantity"] > 0,
                        f"Personal loot was not delivered exactly once: {record}, inventory={count}")
            else:
                require(record is None and count == 0, f"{player.role}: unexpected chest claim")

    def services(self, layout):
        self.go(self.event)
        self.checks["initial_offers"] = {p.profession: self.visit_event(p) for p in self.members}
        accepted = self.retry_service("guest_accept", self.event, lambda: self.accept(self.guest, "LostManifest"))
        self.verify_members(accepted)
        self.checks["host_still_has_offers"] = self.visit_event(self.host)
        self.expect_unavailable(self.guest, "LostManifest")

        chest = self.target("LostManifest")
        self.go(chest)
        for player in self.members:
            player.wait("personal chest ready", lambda s: s.get("can_interact") and s.get("chest_remaining", 0) > 0)

        def claim():
            self.guest.command("interact_room")
            self.guest.wait("personal chest delivered", lambda s: s.get("chest_remaining") == 0)
            return self.track(self.guest, "LostManifest", 1)

        delivered = self.retry_service("guest_chest", chest, claim)
        self.verify_members(delivered, delivered=True)
        self.track(self.guest, "LostManifest", 1)
        self.host.wait("host chest untouched", lambda s: s.get("can_interact") and s.get("chest_remaining", 0) > 0)
        self.guest.wait("guest chest empty", lambda s: s.get("can_interact") and s.get("chest_remaining") == 0)
        self.guest.command("interact_room")
        self.guest.wait("repeat claim rejected", lambda s: "已领取" in s.get("run_message", ""))
        self.progress(self.guest, 0, 1, 0, "未接取", 3)
        self.progress(self.host, 0, 0, 0, "未接取", 0)

        rest = self.room(layout, "Rest")
        self.go(rest)
        for player in self.members:
            player.wait("personal oath available", lambda s: s.get("can_accept_quest"))

        def sign():
            self.host.command("run_click", "AcceptGuardianQuest")
            return self.progress(self.host, 0, 0, 0, "已接取", 0)

        signed = self.retry_service("host_oath", rest, sign)
        self.verify_members(signed, delivered=True, signed=True)
        self.checks["signed"] = self.oaths()
        require(int(signed["Revision"]) == int(accepted["Revision"]) + 2, "Extra save after repeat chest claim")
        return signed

    def oaths(self):
        self.guest.wait("guest can still choose", lambda s: s.get("can_accept_quest"))
        self.disabled(self.host, "AcceptGuardianQuest")
        return {"host": self.progress(self.host, 0, 0, 0, "已接取", 0),
                "guest": self.progress(self.guest, 0, 1, 0, "未接取", 3),
                "event": self.track(self.guest, "LostManifest", 1)}

    def verify(self):
        self.launch("first", fresh=True)
        self.host.command("economy_chart", str(self.seed))
        self.lobby()
        initial = self.depart(chart=True)
        self.characters = {p: UUID(s["character"]) for p, s in zip(self.members, initial)}
        self.expedition = UUID(initial[0]["expedition"])
        self.journal = self.folder / "User-host/Saved/SaveGames" / f"ExpeditionRun_{self.expedition.hex.upper()}.json"
        require(self.journal.resolve(strict=True).is_relative_to(self.folder.resolve()), "Unexpected journal path")
        signed = self.services(self.load_route())

        # Saving on departure would mask a missing service checkpoint.
        for player in reversed(self.members):
            player.stop()
        self.launch("resumed")
        self.balances("no_early_credit", 0, 0, 0, 0)
        self.lobby()
        resumed = self.depart(resume=True)
        for before, after in zip(initial, resumed):
            require(all(before[k] == after[k] for k in ("character", "expedition", "seed", "floor", "generation_digest"))
                    and before["world_run"] != after["world_run"] and after["current_room"] == signed["SafeRoom"],
                    "Cold resume failed to restore this character at the signed oath")
        require(resumed[0]["checkpoint_revision"] == int(signed["Revision"]), "Unexpected cold checkpoint revision")
        layout = self.load_route()
        self.verify_members(self.checkpoint(), delivered=True, signed=True)
        self.checks["cold_resume"] = dict(self.oaths(), room=signed["SafeRoom"], revision=int(signed["Revision"]))
        self.clear_room(layout, self.room(layout, "Boss"))
        self.host.command("gather_guardian_exit")
        self.checks["guardian"] = {"host": self.progress(self.host, 0, 0, 0, "已完成", 2),
                                   "guest": self.progress(self.guest, 0, 1, 0, "未接取", 3)}
        for player in self.members:
            player.wait("guardian exit ready", lambda s: s.get("can_interact"))
            player.command("run_click", "ExtractExpedition")
        self.wait_camp()
        self.balances("settled_once", 2, 3, 0, 1)
        data = json.loads(self.journal.read_text(encoding="utf-8-sig"))["Data"]
        require(data["Outcome"] == "Extracted" and len(data["Members"]) == 2, "Missing extraction decision")
        receipts = {UUID(row["Character"]): row for row in data["Members"]}
        for player, character in self.characters.items():
            receipt = receipts[character]
            guest = player is self.guest
            require(receipt["bAcknowledged"] and receipt["QuestMask"] == (2 if guest else 8)
                    and receipt["EventReward"]["Id"] == ("LostManifest" if guest else "None")
                    and receipt["EventReward"]["Marks"] == (2 if guest else 0), "Incorrect personal quest receipt")
            player.stop(through_camp=True)
        self.launch("settled")
        self.balances("cold_settlement", 2, 3, 0, 1)
        for player in self.members:
            player.stop(through_camp=True)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path, help="Development archive executable")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.set_defaults(seed=2, short=True, travel=False, require_passage=False, screenshots=False)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run) or args.timeout <= 0:
        parser.error("Use a fresh isolated run name and a positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    trial = QuestAutosave(folder, args)
    try:
        trial.verify()
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("quest-autosave.json")
    print(f"LAN quest autosave and settlement checks passed in {folder}")


if __name__ == "__main__":
    main()
