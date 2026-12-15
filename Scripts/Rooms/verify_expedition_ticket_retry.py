"""Block only the LAN guest's ticket, then verify automatic catch-up and a cold offline forfeit."""

import argparse
import hashlib
import json
import re
import time
from pathlib import Path
from uuid import UUID

from verify_expedition_autosave import AutosaveRun
from verify_expedition_quests import QuestRun
from verify_expedition_recovery import reencoded_empty_labels, require
from verify_expedition_resume import ROOT, is_camp_menu


def read_data(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))["Data"]


class TicketRetry(QuestRun):
    checkpoint = AutosaveRun.checkpoint
    published = AutosaveRun.published
    notice = AutosaveRun.notice

    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.leave_blocked = args.leave_blocked
        self.report["leave_blocked"] = self.leave_blocked
        self.report.update(mode="lan_guest_ticket_retry", fixture=(
            "Earn one orb per character in a first LAN extraction. Block only the guest ticket during "
            "the next oath and build purchase. Let the client catch up without another checkpoint. "
            "Cold-start the guest alone and forfeit. Movement and elite damage use the economy probe."
        ))
        self.directories = {p: folder / f"User-{role}/Saved/SaveGames"
                            for p, role in zip(self.members, ("host", "guest"))}

    def prepare(self):
        """Genuine carried orbs distinguish a stale ticket, the guest's latest ticket and the host's ticket."""
        self.launch("first", fresh=True)
        self.host.command("economy_chart", "1551627514")
        self.lobby()
        first = self.depart(chart=True)[0]
        route = self.host.command("economy_route")["recovery"]
        self.clear_room(route, self.room(route, "Elite"))
        self.extract(self.room(route, "Rest"))
        for probe in self.members:
            probe.command("click", "CampQuests")
            self.checks[probe.profession + "_earned"] = self.balance(probe, 2, 1, False, 1)
            probe.command("click", "QuestBack")

        self.lobby()
        states = self.depart(chart=True)
        self.expedition = UUID(states[0]["expedition"])
        require(self.expedition != UUID(first["expedition"]), "Reused the settled expedition")
        self.characters = {p: UUID(s["character"]) for p, s in zip(self.members, states)}
        self.tickets = {p: self.directories[p] / f"ExpeditionTicket_{key.hex.upper()}.json"
                        for p, key in self.characters.items()}
        self.journal = self.directories[self.host] / f"ExpeditionRun_{self.expedition.hex.upper()}.json"
        rest = self.room(self.host.command("economy_route")["recovery"], "Rest")
        self.checks["second_run"] = {"expedition": str(self.expedition), "seed": states[0]["seed"], "room": rest["id"]}
        self.go(rest)
        for probe in self.members:
            probe.wait("second run has one carried orb and a free oath",
                       lambda s: s.get("orbs") == 1 and s.get("can_accept_quest")
                       and s.get("pending_personal_revision") == -1)
        for path in [self.journal, *self.tickets.values()]:
            require(path.resolve(strict=True).is_relative_to(self.folder.resolve()), "Unexpected save location")
        return rest["id"]

    def verify_ticket(self, probe, point, orbs):
        """Check the complete protected inventory and balance by character, independent of party order."""
        character = self.characters[probe]
        ticket = read_data(self.tickets[probe])
        balances = {UUID(k): v for k, v in point["AbandonOrbBalances"].items()}
        bags = {UUID(k): v for k, v in point["AbandonReturns"].items()}
        rows = {UUID(m["Character"]): m for m in read_data(self.journal)["Members"]}
        require(balances.keys() == bags.keys() == rows.keys() == set(self.characters.values()),
                "The host did not save both personal projections")
        require(UUID(ticket["Character"]) == character and UUID(ticket["Expedition"]) == self.expedition
                and ticket["bHost"] is (probe is self.host) and not ticket["bClosed"] and not ticket["bForfeited"]
                and int(ticket["FallbackRevision"]) == int(point["Revision"])
                and ticket["FallbackGeneration"] == rows[character]["InventoryGeneration"]
                and ticket["FallbackInventory"] == bags[character]
                and ticket["FallbackOrbs"] == balances[character] == orbs,
                f"{probe.profession}: ticket disagrees with revision {point['Revision']} or its owner")

    def blocked(self, label, before, room, original, protected):
        """The guest has received the new RPC, but only the host can publish its own ticket."""
        point = self.published(before, room)
        revision = int(point["Revision"])
        self.guest.wait("guest retained the latest rejected projection",
                        lambda s: s.get("pending_personal_save") and s.get("pending_personal_revision") == revision
                        and s.get("can_interact"))
        self.verify_ticket(self.host, point, 1)
        require(self.tickets[self.guest].read_bytes() == original, "The blocked guest ticket changed")
        balances = {UUID(k): v for k, v in point["AbandonOrbBalances"].items()}
        require(balances[self.characters[self.guest]] == protected, "Wrong protected balance on the host")
        until = time.monotonic() + min(self.timeout, 10)
        while time.monotonic() < until:
            view = self.guest.command("layout_widgets", "AutosaveNotice,RetryExpeditionSave")["recovery"]
            notice = view.get("AutosaveNotice", {})
            text = notice.get("text", "")
            if (notice.get("fits") and "个人" in text and "自动重试" in text
                    and not view.get("RetryExpeditionSave", {}).get("fits")):
                self.checks[label] = {"waiting_revision": revision, "guest_protected": protected, "notice": text}
                return point
        raise AssertionError(f"Guest did not see a personal retry notice: {view}")

    def refuse_stale_forfeit(self, original):
        """Leave the level while the ticket is blocked. The old receipt must not close the active run."""
        self.guest.command("run_click", "AskToLeaveExpedition")
        self.guest.command("run_click", "ConfirmLeaveExpedition")
        self.guest.wait("guest returned to offline camp", lambda s: is_camp_menu(s) and s.get("net_mode") == 0)
        profile = self.directories[self.guest] / "LoadSlot_0.json"
        before = profile.read_bytes()
        for button in ("ExpeditionRecordButton", "AbandonExpedition", "ConfirmAbandonExpedition"):
            self.guest.command("click", button)
        decision = self.guest.wait("old ticket cannot authorize offline settlement", lambda s:
                                   "个人消耗记录" in s.get("receipt_feedback", "") and
                                   "未放弃" in s["receipt_feedback"])
        require(before == profile.read_bytes() and original == self.tickets[self.guest].read_bytes(),
                "The refused forfeit changed the profile or closed the old ticket")
        self.checks["stale_forfeit_refused"] = decision["receipt_feedback"]

    def retry(self, room):
        before = self.checkpoint()
        for probe in self.members:
            self.verify_ticket(probe, before, 1)
        ticket = self.tickets[self.guest]
        original = ticket.read_bytes()
        pending = ticket.with_suffix(".json.pending")
        pending.mkdir()
        try:
            self.guest.command("run_click", "AcceptGuardianQuest")
            self.progress(self.guest, 0, 0, 0, "已接取", 0)
            signed = self.blocked("oath", before, room, original, 1)
            self.guest.command("run_click", "SecondProfessionBuild")
            self.guest.wait("guest preview", lambda s: s.get("build_preview"))
            self.guest.command("run_click", "ConfirmProfessionBuild")
            self.guest.wait("guest spent the carried orb", lambda s:
                            s.get("hammer_claimed") and s.get("spent_orbs") == 1 and s.get("orbs") == 0)
            latest = self.blocked("purchase", signed, room, original, 0)
            self.committed = self.journal.read_bytes()
            self.host_ticket = self.tickets[self.host].read_bytes()
            if self.leave_blocked:
                self.refuse_stale_forfeit(original)
        finally:
            pending.rmdir()

        # Only observe the existing probe state until automatic publication completes. No gameplay RPC,
        # departure, resume, manual retry or host checkpoint is allowed to supply the missing revision.
        started = time.monotonic()
        while time.monotonic() - started < min(self.timeout, 15):
            state = self.guest.read_state()
            if self.leave_blocked:
                # No dungeon HUD in camp. Check the ticket after its atomic replacement.
                if not pending.exists() and int(read_data(ticket)["FallbackRevision"]) == int(latest["Revision"]):
                    break
            elif state.get("pending_personal_save") is False and state.get("pending_personal_revision") == -1:
                break
            require(self.guest.process.poll() is None and not state.get("run_failure"), "Guest left during retry")
            time.sleep(0.1)
        else:
            raise AssertionError("The guest did not automatically save its latest projection within 15 seconds")
        elapsed = time.monotonic() - started
        self.verify_ticket(self.guest, latest, 0)
        if not self.leave_blocked:
            self.notice(self.guest, False)
            self.notice(self.host, False)
        require(not pending.exists() and ticket.with_suffix(".json.bak").read_bytes() == original,
                "The guest published a stale intermediate revision or leaked its staging file")
        require(self.journal.read_bytes() == self.committed and self.tickets[self.host].read_bytes() == self.host_ticket,
                "The guest retry modified the host journal or host ticket")
        self.checks["automatic_retry"] = {
            "initial_revision": int(before["Revision"]), "guest_revision": int(latest["Revision"]),
            "seconds": round(elapsed, 3), "journal_sha256": hashlib.sha256(self.committed).hexdigest(),
            "guest_protected": 0, "host_protected": 1, "backup_is_original": True,
        }
        return latest

    def offline(self, latest):
        """A cold guest has only its own ticket. A stale projection would refund the spent orb here."""
        for probe in reversed(self.members):
            probe.stop()
        self.guest.start("guest_offline", "guest")
        self.guest.command("open_character")
        self.guest.wait("original guest alone in camp", lambda s:
                        is_camp_menu(s) and s.get("character") == self.checks["characters"][self.guest.profession])
        self.verify_ticket(self.guest, latest, 0)
        profile = self.directories[self.guest] / "LoadSlot_0.json"
        before = read_data(profile)
        ticket = read_data(self.tickets[self.guest])
        require(before["ElementOrbs"] == 1, "The purchase changed the permanent profile before settlement")
        for button in ("ExpeditionRecordButton", "AbandonExpedition", "ConfirmAbandonExpedition"):
            self.guest.command("click", button)
        self.guest.wait("offline forfeit committed", lambda s: "已保存本次远征决定" in s.get("receipt_feedback", ""))
        self.guest.command("click", "BackFromRecord")
        self.guest.command("click", "CampQuests")
        self.checks["cold_offline_forfeit"] = self.balance(self.guest, 2, 0, False, 1)
        self.guest.command("click", "QuestBack")
        self.guest.stop(through_camp=True)
        after = read_data(profile)
        closed = read_data(self.tickets[self.guest])
        receipts = {UUID(k): v for k, v in after["InventoryExtractionReceipts"].items()}
        receipt = receipts[self.expedition]
        expected, labels = reencoded_empty_labels(ticket["FallbackInventory"], after["Inventory"])
        self.checks["reencoded_empty_slot_labels"] = labels
        require(after["Inventory"] == expected, "Offline forfeit did not return exactly the protected inventory")
        require(closed["bClosed"] and closed["bForfeited"] and closed["Expedition"] == ticket["Expedition"]
                and len(receipts) == 2 and receipt["bOfflineForfeit"] and receipt["Outcome"] == "Abandoned"
                and receipt["ReturnedOrbs"] == after["ElementOrbs"] == 0
                and int(after["InventoryGeneration"]) == int(before["InventoryGeneration"]) + 1
                and after["QuestAccount"] == before["QuestAccount"] and receipt["QuestMask"] == 0,
                "The offline forfeit refunded the orb, retained unextracted loot or awarded quest credit")
        require(self.journal.read_bytes() == self.committed and self.tickets[self.host].read_bytes() == self.host_ticket,
                "The offline guest changed the authoritative save or the host's personal ticket")

    def verify(self):
        room = self.prepare()
        self.offline(self.retry(room))
        self.report["passed"] = True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--leave-blocked", action="store_true",
                        help="Go to camp and try to forfeit while the latest ticket still cannot be written")
    parser.set_defaults(short=True)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run) or args.timeout <= 0:
        parser.error("Use a fresh isolated run name and a positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    directory = ROOT / "Saved/Rooms/Network" / args.run
    directory.mkdir(parents=True, exist_ok=False)
    trial = TicketRetry(directory, args)
    try:
        trial.verify()
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("ticket-retry.json")
    print(f"Guest ticket retry and cold offline forfeit passed in {directory}")
