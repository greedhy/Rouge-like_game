"""Exercise LAN expedition resume and receipt recovery across independently restarted game processes."""

import argparse
import json
import re
import time
from copy import deepcopy
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from verify_expedition_resume import ROOT, ResumeProbe, is_camp_menu


def require(result, description):
    if not result:
        raise AssertionError(description)


def reencoded_empty_labels(expected, actual):
    """Adjust only standalone UE's re-export of the default empty FText. Preserve every real slot field."""
    result = deepcopy(expected)
    changed = 0
    for previous, current in zip(result["Slots"], actual["Slots"]):
        if (previous["Quantity"] == 0 and not previous["ItemDefinitionId"]
                and previous["RollData"]["RarityName"] == '""'
                and current["RollData"]["RarityName"] == 'INVTEXT("")'):
            previous["RollData"]["RarityName"] = 'INVTEXT("")'
            changed += 1
    return result, changed


def saved_receipt(observation):
    return {key: observation.get(key) for key in ("saved_count", "saved_instance", "inventory_generation", "ticket_closed")}


class ExpeditionRecovery:
    def __init__(self, folder, args):
        self.folder = folder
        self.host = ResumeProbe(folder, args.run, args.game_exe, args.rhi, args.timeout, "Mage")
        self.guest = ResumeProbe(folder, args.run, args.game_exe, args.rhi, args.timeout, "Stander")
        self.timeout = args.timeout
        self.checks = {}
        self.report = {
            "run": args.run,
            "executable": self.host.report["executable"],
            "rhi": args.rhi,
            "checks": self.checks,
            "fixture": "Add one war hammer to the live guest working backpack and persist the team decision before dispatch.",
            "passed": False,
        }

    def pair(self, suffix, new_profiles=False, floor_travel=False, expedition_build=False, economy=False, *,
             performance=False):
        with ThreadPoolExecutor(max_workers=2) as executor:
            host = executor.submit(self.host.start, "host_" + suffix, "host", floor_travel, expedition_build, economy,
                                   performance=performance)
            guest = executor.submit(self.guest.start, "guest_" + suffix, "guest", floor_travel, expedition_build, economy,
                                    performance=performance)
            host.result()
            guest.result()
        for probe, title in ((self.host, "RecoveryHost"), (self.guest, "RecoveryGuest")):
            if new_profiles:
                probe.command("create_character", title, probe.profession)
            else:
                probe.command("open_character")
            probe.wait("selected character opens camp", is_camp_menu)

    def lobby(self):
        self.host.command("click", "MultiplayerButton")
        self.host.command("click", "CreateRoomButton")
        room = self.host.wait("listen lobby is ready", lambda s: s.get("is_owner") and s.get("password"))
        self.guest.command("click", "MultiplayerButton")
        self.guest.command("click", "OpenJoinButton")
        self.guest.command("input", room["password"], "JoinPassword")
        self.guest.command("click", "JoinRoomButton")
        for probe in (self.host, self.guest):
            probe.wait("both selected profiles joined the lobby",
                       lambda s: s.get("world") == "RoomLobby"
                       and sorted(s.get("players", [])) == ["RecoveryGuest", "RecoveryHost"])

    def ready(self, probe, net_mode, party_count):
        return probe.wait("expedition generation and entry checkpoint are ready",
                          lambda s: s.get("world") == "L_RoguelikeRun" and s.get("net_mode") == net_mode
                          and s.get("generation_participants") == party_count and s.get("generation_ready")
                          and s.get("run_exploring") and s.get("character") and s.get("expedition")
                          and s.get("world_run") and s.get("generation_digest")
                          and s.get("current_room") not in (None, "", "None")
                          and (net_mode == 3 or s.get("checkpoint_revision", 0) > 0))

    def depart(self, resume=False, *, chart=False):
        self.guest.command("click", "ReadyRoomButton")
        self.host.wait("remote ready confirmation reached host", lambda s: s.get("start_button_enabled"))
        if resume:
            self.host.command("click", "LobbyExpeditionRecordButton")
            self.host.command("click", "ResumeExpedition")
        elif chart:
            self.host.command("click", "LobbyCartographerButton")
            self.host.command("click", "ChartDepartureButton")
        else:
            self.host.command("click", "StartRoomButton")
        host = self.ready(self.host, 2, 2)
        guest = self.ready(self.guest, 3, 2)
        require(host["expedition"] == guest["expedition"] and host["generation_digest"] == guest["generation_digest"],
                "Host and guest disagree on the active expedition or generated floor")
        return host, guest

    def return_party(self):
        self.host.command("run_click", "AskToLeaveExpedition")
        self.host.command("run_click", "ConfirmLeaveExpedition")
        for probe in (self.host, self.guest):
            probe.wait("returned to camp", is_camp_menu)
            probe.stop()

    @staticmethod
    def observe(probe, run="", guest=""):
        return probe.command("observe_recovery", run, guest)["recovery"]

    def await_observation(self, probe, description, predicate, run="", guest=""):
        until = time.monotonic() + self.timeout
        while time.monotonic() < until:
            observation = self.observe(probe, run, guest)
            if predicate(observation):
                return observation
            time.sleep(0.2)
        raise TimeoutError(description)

    def verify(self):
        self.pair("initial", new_profiles=True)
        self.lobby()
        first_host, first_guest = self.depart()
        require(first_guest.get("network_identity_digest"), "Original guest has no observed LAN identity")
        self.checks["first_safe_point"] = {key: first_host[key] for key in ("expedition", "seed", "generation_digest")}
        self.return_party()

        self.pair("resumed")
        self.lobby()
        resumed_host, resumed_guest = self.depart(resume=True)
        for key in ("character", "expedition", "seed", "generation_digest", "floor"):
            require(resumed_guest[key] == first_guest[key], f"Cold LAN resume changed {key}")
        require(resumed_host["world_run"] != first_host["world_run"], "Resume should create a new world-run ID")
        require(first_host.get("safe_room") and resumed_host.get("safe_room") == first_host["safe_room"]
                and resumed_guest.get("current_room") == first_host["safe_room"], "LAN resume did not restore the saved room")
        require(resumed_guest.get("network_identity_digest")
                and resumed_guest["network_identity_digest"] != first_guest["network_identity_digest"],
                "Guest LAN identity did not change after restart")
        self.checks["original_member_resumed_after_network_id_changed"] = True

        staged = self.host.command("stage_payout")["recovery"]
        require(staged["guest"] == first_guest["character"], "Payout was not addressed to the original guest")
        require(not self.observe(self.host, staged["expedition"], staged["guest"])["acknowledged"],
                "Host received acknowledgement before delivery")
        require(self.observe(self.guest)["saved_count"] == 0, "Guest received permanent loot before querying the host")
        self.checks["undelivered_decision_persisted"] = staged
        self.return_party()

        self.pair("claim")
        self.lobby()
        self.guest.command("click", "LobbyExpeditionRecordButton")
        self.guest.command("click", "ReconcileExpedition")
        self.guest.wait("guest UI received host acknowledgement", lambda s: s.get("receipt_confirmed"))
        claimed = self.observe(self.guest)
        require(claimed["ticket_closed"] and claimed["saved_count"] == 1
                and claimed.get("saved_instance") == staged["instance"], "Guest did not save the issued item and close the ticket")
        ack = self.observe(self.host, staged["expedition"], staged["guest"])
        require(ack["acknowledged"] and ack["saved_count"] == 0, "Host journal or personal inventory is incorrect after guest ACK")
        self.checks["guest_reconciled_once_in_original_host_lobby"] = claimed
        self.guest.command("click", "ReconcileExpedition")
        self.guest.wait("guest UI received the replay acknowledgement", lambda s: s.get("receipt_confirmed"))
        require(self.observe(self.guest) == claimed, "Replayed acknowledgement changed the guest's saved inventory")
        self.checks["receipt_replay_preserved_inventory"] = True
        self.guest.command("click", "BackFromRecord")
        self.guest.command("click", "LeaveRoomButton")
        self.guest.wait("guest returned to their camp", is_camp_menu)
        self.guest.stop(through_camp=True)
        self.host.stop()

        self.guest.start("guest_solo", "guest")
        self.guest.command("open_character")
        self.guest.wait("same role opened in offline camp",
                        lambda s: is_camp_menu(s) and s.get("character") == first_guest["character"])
        require(saved_receipt(self.observe(self.guest)) == saved_receipt(claimed),
                "The original character did not reload the same payout from disk")
        self.guest.command("click", "SinglePlayerButton")
        self.ready(self.guest, 0, 1)
        self.guest.command("equip_recovery_weapon")
        equipped = self.await_observation(self.guest, "War hammer did not equip",
                                          lambda s: s.get("working_equipped") and s.get("working_count") == 1
                                          and s.get("working_instance") == staged["instance"])
        self.checks["guest_equipped_the_same_instance_after_solo_restart"] = equipped
        self.guest.command("ability_input", "InputTag.LMB")
        def played_hammer_attack(state):
            return next((path for path in state.get("stander_montages", ())
                         if path.startswith("owner:") and "/Weapons/Hammer/Animations/AM_Attack" in path), "")

        attack = self.guest.wait("equipped hammer played an attack montage", played_hammer_attack)
        self.checks["guest_attacked_with_returned_hammer"] = played_hammer_attack(attack)
        self.guest.stop()
        self.report["passed"] = True

    def finish(self, report_name="recovery-validation.json"):
        self.report["processes"] = {**self.host.report["processes"], **self.guest.report["processes"]}
        for probe in (self.host, self.guest):
            if probe.process and probe.process.poll() is None:
                probe.process.terminate()
                probe.process.wait(timeout=30)
        (self.folder / report_name).write_text(
            json.dumps(self.report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--game-exe", type=Path, help="Native Development game executable from the archive")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = ExpeditionRecovery(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish()
    print(f"{len(runner.checks)} LAN recovery checks passed: {folder / 'recovery-validation.json'}")


if __name__ == "__main__":
    main()
