"""Exercise real LAN settlement, staging-file write faults and repeated receipts in isolated saves."""

import argparse
import hashlib
import re
from contextlib import contextmanager
from pathlib import Path
from uuid import UUID

from verify_expedition_route_performance import ExpeditionRecovery, ROOT, RoutePerformance, SEED, require
from verify_expedition_resume import is_camp_menu


WRITE_FAILURE = "无法完整写入暂存文件"


def slot_hash(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


@contextmanager
def block_staging_file(slot):
    # FVerifiedLocalSave stages the next JSON beside the current file before atomically replacing it.
    require(slot.is_file() and slot.suffix == ".json", f"Expected an existing isolated JSON save: {slot}")
    blocker = slot.with_suffix(".json.pending")
    blocker.mkdir()
    try:
        yield
    finally:
        blocker.rmdir()


class SettlementFaults(RoutePerformance):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.report["fixture"] = (
            "Clear the published room and let the guest collect a real rolled room reward. "
            "Block only pending writes for generated test saves. Resolve recovery through the normal lobby and camp UI."
        )

    def save_path(self, role, name):
        folder = (self.folder / f"User-{role}" / "Saved/SaveGames").resolve(strict=True)
        require(folder.is_relative_to(self.folder.resolve()) and role in ("host", "guest"),
                "The save fault must stay inside the isolated run")
        return folder / name

    def votes(self):
        self.host.command("run_click", "ExtractExpedition")
        self.guest.wait("host's first vote is visible on the guest",
                        lambda row: "撤离 1" in row.get("exit_votes", ""))
        self.guest.command("run_click", "ExtractExpedition")

    def stored_item(self, probe, item):
        saved = probe.command("route_saved")["recovery"]["bag"]
        return [slot for slot in saved if slot["instance"] == item["instance"]]

    def guest_record(self):
        self.guest.command("click", "LobbyExpeditionRecordButton")
        self.guest.wait("record reopened without a past acknowledgement", lambda row: not row.get("receipt_confirmed"))

    def receipt_error(self):
        return self.guest.wait("guest record displays the staging failure of this attempt",
                               lambda row: WRITE_FAILURE in row.get("receipt_feedback", ""))["receipt_feedback"]

    def close_without_host(self, guest_id, guest_slot, committed_inventory, item):
        """Restart the guest alone after the character write succeeded but the ticket write failed."""
        self.guest.stop()
        self.host.stop()
        self.guest.start("guest_local_close", "guest", True, True, True)
        self.guest.command("open_character")
        self.guest.wait("cold guest alone in camp", lambda row: is_camp_menu(row)
                        and row.get("net_mode") == 0 and row.get("character") == guest_id)
        require(not ExpeditionRecovery.observe(self.guest)["ticket_closed"], "Ticket was closed before confirmation")
        self.guest.command("click", "ExpeditionRecordButton")
        self.guest.command("click", "ReconcileExpedition")
        require(ExpeditionRecovery.observe(self.guest)["ticket_closed"], "Local confirmation left the ticket open")
        require(self.stored_item(self.guest, item) == [item] and slot_hash(guest_slot) == committed_inventory,
                "Local ticket closure rewrote the paid profile or altered the rolled reward")
        self.checks["offline_ticket_closed"] = True
        self.checks["delivered_copies"] = 1
        self.guest.stop()
        self.report["passed"] = True

    def verify(self, local_close=False):
        self.pair("fault", new_profiles=True, floor_travel=True, expedition_build=True, economy=True)
        self.host.command("economy_chart", str(SEED))
        self.lobby()
        host, guest = self.depart(chart=True)
        require(host["seed"] == SEED, "The expected ordinary encounter chart did not load")
        run_id, guest_id = host["expedition"], guest["character"]
        journal = self.save_path("host", f"ExpeditionRun_{UUID(run_id).hex.upper()}.json")
        ticket = self.save_path("guest", f"ExpeditionTicket_{UUID(guest_id).hex.upper()}.json")
        host_slot = self.save_path("host", "LoadSlot_0.json")
        guest_slot = self.save_path("guest", "LoadSlot_0.json")

        route = self.host.command("economy_route")["recovery"]["route"]
        room = next(entry["id"] for entry in route if entry["role"] == "Combat")
        rest = next(entry["id"] for entry in route if entry["role"] == "Rest")
        baseline = set(self.instances(self.sample(self.host), "drops"))
        self.host.command("economy_move", room)
        self.checks["production_waves"] = self.clear_room(room)
        item = self.collect(baseline)
        self.host.command("economy_move", rest)
        for probe in self.members.values():
            probe.wait("rest room enables the real exit vote",
                       lambda row: row.get("current_room") == rest and row.get("can_interact"))

        before_host, before_guest = slot_hash(host_slot), slot_hash(guest_slot)
        before_journal = slot_hash(journal)
        with block_staging_file(journal):
            self.votes()
            failed = {}
            for role, probe in self.members.items():
                state = probe.wait("journal write failure is shown without travelling",
                                   lambda row: row.get("world") == "L_RoguelikeRun"
                                   and WRITE_FAILURE in row.get("exit_votes", ""))
                failed[role] = state["exit_votes"]
            require(slot_hash(journal) == before_journal and slot_hash(host_slot) == before_host
                    and slot_hash(guest_slot) == before_guest,
                    "The failed decision changed a committed file or delivered a payout")
        self.checks["authority_write_failure"] = failed
        print("Failed authority write preserved the journal and both original profiles", flush=True)

        with block_staging_file(host_slot), block_staging_file(guest_slot):
            self.votes()
            camps = {name: probe.wait("the committed decision returns both participants to camp",
                                     lambda row: is_camp_menu(row)
                                     and not row.get("busy")) for name, probe in self.members.items()}
            self.checks["camp_notice"] = {name: state.get("error", "") for name, state in camps.items()}
            receipt = self.host.command("read_guardian_settlement", run_id)["recovery"]
            require(receipt["extracted"] and slot_hash(journal) != before_journal,
                    "The authorized retry did not commit the team decision")
            require(slot_hash(host_slot) == before_host and slot_hash(guest_slot) == before_guest
                    and not ExpeditionRecovery.observe(self.host)["ticket_closed"]
                    and not ExpeditionRecovery.observe(self.guest)["ticket_closed"]
                    and not ExpeditionRecovery.observe(self.host, run_id, guest_id)["acknowledged"],
                    "Failed personal writes must preserve both inventories and leave the guest awaiting delivery")
            require(all(WRITE_FAILURE in notice and "远征记录" in notice
                        for notice in self.checks["camp_notice"].values()),
                    "The personal settlement write error did not survive the return to camp on both ends")
        for probe in self.members.values():
            probe.command("click", "DismissRoomErrorButton")
            probe.stop(through_camp=True)

        self.pair("retry", floor_travel=True, expedition_build=True, economy=True)
        self.lobby()
        self.host.command("click", "LobbyExpeditionRecordButton")
        self.host.command("click", "ReconcileExpedition")
        own = ExpeditionRecovery.observe(self.host, run_id, host["character"])
        require(own["ticket_closed"] and own["acknowledged"] and self.stored_item(self.host, item) == [],
                "The host's personal settlement must recover independently of the guest's item")
        self.checks["host_recovered_personal_settlement"] = True
        self.host.command("click", "BackFromRecord")
        # A returning guest can have readied the old reservation before learning about the terminal decision.
        self.guest.command("click", "ReadyRoomButton")
        self.host.wait("original guest reservation is ready", lambda s: s.get("start_button_enabled"))
        self.guest_record()
        with block_staging_file(ticket):
            self.guest.command("click", "ReconcileExpedition")
            self.checks["ticket_write_failure"] = self.receipt_error()
            require(self.stored_item(self.guest, item) == [item]
                    and not ExpeditionRecovery.observe(self.guest)["ticket_closed"]
                    and not ExpeditionRecovery.observe(self.host, run_id, guest_id)["acknowledged"],
                    "Ticket failure should leave exactly one committed guest item and no ACK")
            committed_inventory = slot_hash(guest_slot)
        if local_close:
            self.close_without_host(guest_id, guest_slot, committed_inventory, item)
            return
        before_ack = slot_hash(journal)

        with block_staging_file(journal):
            self.guest.command("click", "BackFromRecord")
            self.guest_record()
            self.guest.command("click", "ReconcileExpedition")
            self.checks["ack_write_failure"] = self.receipt_error()
            require(ExpeditionRecovery.observe(self.guest)["ticket_closed"]
                    and slot_hash(guest_slot) == committed_inventory and slot_hash(journal) == before_ack
                    and not ExpeditionRecovery.observe(self.host, run_id, guest_id)["acknowledged"],
                    "A failed ACK should leave the guest's closed ticket and original receipt intact")
            self.host.wait("closing the old reservation revoked readiness",
                           lambda s: s.get("world") == "RoomLobby" and s.get("start_button_enabled") is False)
            self.checks["old_reservation_unreadied"] = True

        for name in ("late_ack", "replayed_ack"):
            self.guest.command("click", "BackFromRecord")
            self.guest_record()
            self.guest.command("click", "ReconcileExpedition")
            self.guest.wait("the host acknowledges this fresh record query", lambda row: row.get("receipt_confirmed"))
            require(ExpeditionRecovery.observe(self.host, run_id, guest_id)["acknowledged"]
                    and slot_hash(guest_slot) == committed_inventory and self.stored_item(self.guest, item) == [item],
                    "The confirmed replay lost, changed, or duplicated the committed guest item")
            self.checks[name] = slot_hash(journal)
        require(self.checks["late_ack"] != before_ack and self.checks["replayed_ack"] == self.checks["late_ack"],
                "The acknowledgement must update the authority journal only once")
        require(self.stored_item(self.host, item) == [], "The guest's equipment entered the host's inventory")
        self.guest.command("click", "BackFromRecord")
        self.guest.command("click", "LeaveRoomButton")
        self.guest.wait("guest returns to camp on their own", is_camp_menu)
        self.guest.stop(through_camp=True)
        self.host.stop()

        self.guest.start("guest_verify_cold", "guest", True, True, True)
        self.guest.command("open_character")
        self.guest.wait("the original guest opens in standalone camp", lambda row:
                        is_camp_menu(row) and row.get("net_mode") == 0
                        and row.get("character") == guest_id)
        require(self.stored_item(self.guest, item) == [item] and slot_hash(guest_slot) == committed_inventory,
                "The cold standalone guest could not reload exactly one rolled item")
        self.checks["cold_guest_item"] = item
        self.checks["delivered_copies"] = 1
        self.checks["ack_replays"] = 2
        self.guest.stop(through_camp=True)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", required=True, type=Path)
    parser.add_argument("--local-close", action="store_true",
                        help="Restart offline between the guest's personal inventory and ticket commits")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    args.game_exe = args.game_exe.resolve(strict=True)
    args.timeout, args.smoke = 45, True
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    trial = SettlementFaults(folder, args)
    try:
        trial.verify(args.local_close)
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("settlement-faults.json")
    print(f"LAN settlement fault validation passed: {folder / 'settlement-faults.json'}")


if __name__ == "__main__":
    main()
