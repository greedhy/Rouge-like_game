"""Recover a stale guest's carried inventory after shutdown and re-query the original LAN host."""

import argparse
import hashlib
import re
import time
from pathlib import Path

from verify_expedition_recovery import reencoded_empty_labels, require
from verify_expedition_resume import ROOT, is_camp_menu
from verify_expedition_ticket_retry import TicketRetry, read_data


def stamp(path):
    """An unchanged replay must not rotate the previous ticket or rewrite the original."""
    return path.stat().st_mtime_ns, hashlib.sha256(path.read_bytes()).hexdigest()


class GuestResync(TicketRetry):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.block_query = args.retry
        self.last_potion = args.last_potion
        self.report.update(mode="guest_cold_checkpoint_resync", retry=args.retry, fixture=(
            "Two isolated profiles earn one orb each. The guest spends its orb in the second run, "
            "but its ticket cannot be updated until the guest process exits. Rejoin the original "
            "host in a fresh lobby, query the active run, then forfeit and reopen the guest offline."
        ))
        if self.last_potion:
            self.report["fixture"] += " Buy one health potion, extract it and empty its stack before the blocked oath."

    def extract(self, rest):
        """Optional real shop delivery exercises empty-slot serialization in a packaged game."""
        if self.last_potion:
            route = self.host.command("economy_route")["recovery"]
            self.go(self.room(route, "Merchant"))
            index, offer = next((i, item) for i, item in enumerate(route["offers"]) if item["item"] == "HealthPotion")
            before = self.observe(self.guest)
            require(before["health_potions"] == 0 and before["coins"] >= offer["price"],
                    "Expected an empty potion stack and enough coins for one potion")
            self.guest.command("run_click", f"RegionalOffer{index}")
            self.sample(lambda s: s["coins"] == before["coins"] - offer["price"] and s["health_potions"] == 1,
                        self.guest, "Guest did not receive exactly one potion")
        super().extract(rest)

    def verify_ticket(self, probe, point, orbs):
        """A lobby reply reads the disk journal first. Normalize only re-exported empty slot text."""
        if probe is self.guest:
            bags = point["AbandonReturns"].copy()
            key = str(self.characters[probe]).upper()
            actual = read_data(self.tickets[probe])["FallbackInventory"]
            bags[key], count = reencoded_empty_labels(bags[key], actual)
            if count:
                self.checks["lobby_empty_labels"] = count
            point = {**point, "AbandonReturns": bags}
        super().verify_ticket(probe, point, orbs)

    def interrupt(self, room):
        """Keep the same staging path blocked through the guest's final shutdown flush."""
        before = self.checkpoint()
        for probe in self.members:
            self.verify_ticket(probe, before, 1)
        ticket = self.tickets[self.guest]
        self.stale = ticket.read_bytes()
        self.profile = self.directories[self.guest] / "LoadSlot_0.json"
        self.unsettled = self.profile.read_bytes()
        pending = ticket.with_suffix(".json.pending")
        pending.mkdir()
        try:
            if self.last_potion:
                slots = read_data(ticket)["FallbackInventory"]["Slots"]
                index, = (i for i, slot in enumerate(slots) if slot["ItemDefinitionId"] == "BackpackItem:HealthPotion")
                require(slots[index]["Quantity"] == self.observe(self.guest)["health_potions"] == 1,
                        "The first extraction did not carry one potion into the second expedition")
                self.guest.command("economy_potion", "HealthPotion")
                self.sample(lambda s: s["health_potions"] == 0, self.guest, "Last potion was not consumed")
                self.checks["spent_stack"] = {"index": index, "instance": slots[index]["ItemInstanceId"]}
            self.guest.command("run_click", "AcceptGuardianQuest")
            self.progress(self.guest, 0, 0, 0, "已接取", 0)
            signed = self.blocked("oath", before, room, self.stale, 1)
            self.guest.command("run_click", "SecondProfessionBuild")
            self.guest.wait("guest preview", lambda s: s.get("build_preview"))
            self.guest.command("run_click", "ConfirmProfessionBuild")
            self.guest.wait("guest consumed its only orb", lambda s:
                            s.get("hammer_claimed") and s.get("spent_orbs") == 1 and s.get("orbs") == 0)
            latest = self.blocked("purchase", signed, room, self.stale, 0)
            self.committed = self.journal.read_bytes()
            self.host_ticket = self.tickets[self.host].read_bytes()
            self.refuse_stale_forfeit(self.stale)
            self.guest.command("click", "BackFromRecord")
            self.guest.stop(through_camp=True)
            require(pending.is_dir() and ticket.read_bytes() == self.stale,
                    "Ticket was not stale at process exit")
        finally:
            pending.rmdir()
        self.host.stop()
        self.checks["blocked_until_shutdown"] = {
            "old_revision": int(before["Revision"]), "latest_revision": int(latest["Revision"]),
            "ticket_orbs": read_data(ticket)["FallbackOrbs"], "actual_guest_orbs": 0,
            "host_journal_sha256": hashlib.sha256(self.committed).hexdigest(),
        }
        return latest

    def query(self, label, expected):
        """Start from a cleared record page so the previous RPC response cannot satisfy this query."""
        self.guest.command("click", "LobbyExpeditionRecordButton")
        self.guest.wait("fresh record", lambda s: not s.get("receipt_feedback"))
        self.guest.command("click", "ReconcileExpedition")
        reply = self.guest.wait("host replied to active-run query", lambda s:
                                s.get("receipt_feedback") and not s["receipt_feedback"].startswith("正在向"))
        message = reply["receipt_feedback"]
        self.checks[label] = message
        persisted = read_data(self.tickets[self.guest])
        self.checks[label + "_ticket"] = {
            "revision": int(persisted["FallbackRevision"]), "orbs": persisted["FallbackOrbs"],
            "closed": persisted["bClosed"],
        }
        require(expected in message, f"Expected '{expected}' in active-run reply, saw '{message}'")
        self.guest.command("click", "BackFromRecord")

    def reconnect(self, latest):
        self.launch("requery")
        ticket = self.tickets[self.guest]
        pending = ticket.with_suffix(".json.pending")
        require(ticket.read_bytes() == self.stale and read_data(ticket)["FallbackOrbs"] == 1
                and self.profile.read_bytes() == self.unsettled and self.journal.read_bytes() == self.committed,
                "Cold start changed a stale ticket, a profile, or the original host checkpoint")
        self.lobby()
        require(ticket.read_bytes() == self.stale, "The fault must still be present before the first query")
        if self.block_query:
            pending.mkdir()
            try:
                self.query("blocked_lobby_reply", "自动重试")
                require(ticket.read_bytes() == self.stale, "Rejected lobby write changed the old ticket")
            finally:
                pending.rmdir()
            deadline = time.monotonic() + min(self.timeout, 15)
            while time.monotonic() < deadline:
                if int(read_data(ticket)["FallbackRevision"]) == int(latest["Revision"]):
                    break
                require(self.guest.process.poll() is None, "Guest exited while waiting for retry")
                time.sleep(0.1)
            self.verify_ticket(self.guest, latest, 0)
        else:
            self.query("lobby_reply", "已核对个人消耗")
        self.verify_ticket(self.guest, latest, 0)
        self.verify_ticket(self.host, latest, 1)
        backup = ticket.with_suffix(".json.bak")
        require(backup.read_bytes() == self.stale and not pending.exists(), "Wrong backup after catch-up")
        previous = stamp(ticket), stamp(backup)
        self.query("replayed_reply", "已核对个人消耗")
        self.verify_ticket(self.guest, latest, 0)
        require((stamp(ticket), stamp(backup)) == previous, "Duplicate query rewrote the ticket or its backup")
        require(self.journal.read_bytes() == self.committed and self.tickets[self.host].read_bytes() == self.host_ticket
                and self.profile.read_bytes() == self.unsettled, "A query changed the journal or settled the profile")
        self.checks["resynced"] = {"revision": int(latest["Revision"]), "guest_orbs": 0, "host_orbs": 1,
                                   "replay_unchanged": True, "backup_is_stale_ticket": True}
        self.guest.command("click", "LeaveRoomButton")
        self.guest.wait("back to offline camp", is_camp_menu)

    def verify(self):
        latest = self.interrupt(self.prepare())
        self.reconnect(latest)
        self.offline(latest)
        if self.last_potion:
            paid = read_data(self.profile)["Inventory"]["Slots"]
            spent = self.checks["spent_stack"]
            require(paid[spent["index"]]["Quantity"] == 0
                    and all(slot["ItemInstanceId"] != spent["instance"]
                            and slot["ItemDefinitionId"] != "BackpackItem:HealthPotion" for slot in paid),
                    "Forfeit restored a consumed potion or retained the instance of the empty stack")
            spent["quantity_after_forfeit"] = 0
        # A separate process reads the closed ticket and receipt. There must be no second settlement.
        ticket = self.tickets[self.guest]
        closed = stamp(ticket), stamp(self.profile)
        self.guest.start("guest_after_forfeit", "guest")
        self.guest.command("open_character")
        self.guest.wait("same guest after offline settlement", lambda s:
                        is_camp_menu(s) and s.get("character") == self.checks["characters"][self.guest.profession])
        self.guest.command("click", "CampQuests")
        self.checks["closed_cold_balance"] = self.balance(self.guest, 2, 0, False, 1)
        self.guest.command("click", "QuestBack")
        self.guest.stop(through_camp=True)
        require((stamp(ticket), stamp(self.profile)) == closed, "Reopening repeated the guest's settlement")
        self.checks["closed_cold_unchanged"] = True
        self.report["passed"] = True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--retry", action="store_true", help="Block the first lobby query and wait for auto-retry")
    parser.add_argument("--last-potion", action="store_true", help="Carry one potion through extraction and consume it")
    parser.set_defaults(short=True, leave_blocked=True)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run) or args.timeout <= 0:
        parser.error("Use a fresh isolated run name and a positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    directory = ROOT / "Saved/Rooms/Network" / args.run
    require(directory.resolve() == directory, "Refuse redirected test directories")
    directory.mkdir(parents=True, exist_ok=False)
    trial = GuestResync(directory, args)
    try:
        trial.verify()
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("guest-resync.json")
    print(f"Guest cold re-query, offline forfeit and replay passed in {directory}")
