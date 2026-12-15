"""Exercise expedition recovery on real LAN connections with UE packet emulation."""

import argparse
import json
import re
import time
from copy import copy
from pathlib import Path
from uuid import UUID

from verify_expedition_settlement_faults import (ExpeditionRecovery, ROOT, SEED, SettlementFaults,
                                                 WRITE_FAILURE, block_staging_file, require, slot_hash)
from verify_expedition_floor_travel import FloorTravel
from verify_expedition_resume import is_camp_menu


def read_links(trial, point):
    readings = {}
    for role, probe in (("host", trial.host), ("guest", trial.guest)):
        profile = probe.read_state().get("network_emulation")
        lag, loss = probe.network_emulation
        require(profile is not None, f"{role} did not expose the active GameNetDriver at {point}")
        require(profile["outgoing_lag_ms"] == lag and profile["outgoing_loss_percent"] == loss
                and profile["outgoing_lag_variance_ms"] == 0
                and profile["incoming_lag_min_ms"] == profile["incoming_lag_max_ms"] == 0
                and profile["incoming_loss_percent"] == 0, f"Unexpected {role} network profile at {point}: {profile}")
        readings[role] = profile
    trial.checks.setdefault("network_readbacks", {})[point] = readings


def start_chart(trial, suffix, *, performance=False):
    trial.pair(suffix, new_profiles=True, floor_travel=True, expedition_build=True, economy=True, performance=performance)
    trial.host.command("economy_chart", str(SEED))
    trial.lobby()
    read_links(trial, "lobby")
    first = trial.depart(chart=True)
    require(all(state["seed"] == SEED for state in first), "The published first-floor chart did not load")
    read_links(trial, "first_floor")
    return first


def terminate(probe):
    # Only the owned child process is terminated. There is no leave request or network goodbye.
    probe.process.kill()
    code = probe.process.wait(timeout=30)
    require(code != 0, f"{probe.role} did not terminate abnormally")
    probe.report["processes"][probe.role]["exit_code"] = code
    return code


def reconnect_guest(trial):
    room = trial.host.wait("original lobby is still available", lambda row: row.get("password") and row.get("is_owner"))
    trial.guest.start("guest_reconnected", "guest", True, True, True)
    trial.guest.command("open_character")
    trial.guest.wait("guest reopens their character at camp", lambda row:
                     is_camp_menu(row))
    trial.guest.command("click", "MultiplayerButton")
    trial.guest.command("click", "OpenJoinButton")
    trial.guest.command("input", room["password"], "JoinPassword")
    trial.guest.command("click", "JoinRoomButton")
    for probe in (trial.host, trial.guest):
        probe.wait("both original characters are in the same lobby", lambda row:
                   row.get("world") == "RoomLobby"
                   and sorted(row.get("players", [])) == ["RecoveryGuest", "RecoveryHost"])


class CombatDisconnect(ExpeditionRecovery):
    def verify(self):
        self.report["fixture"] = "Enter the authored combat wave and temporarily raise only player endurance."
        before = start_chart(self, "combat", performance=True)
        self.host.command("perf_prepare_party")
        route = self.host.command("economy_route")["recovery"]["route"]
        room = next(row["id"] for row in route if row["role"] == "Combat")
        self.host.command("economy_move", room)
        until = time.monotonic() + 20
        while time.monotonic() < until:
            sample = self.host.command("perf_arm_wave", "route")["recovery"]
            if sample["ready"]:
                break
        else:
            raise TimeoutError("The authored wave did not start")
        fighting = self.host.wait("both members are in live combat and have taken damage", lambda row:
                                  row.get("perf_combat", {}).get("in_wave")
                                  and row["perf_combat"]["party_health_loss"] > 0)
        read_links(self, "before_guest_disconnect")
        self.checks["active_encounter"] = {"room": room, **fighting["perf_combat"]}
        run_id = before[0]["expedition"]
        journal = self.folder / "User-host/Saved/SaveGames" / f"ExpeditionRun_{UUID(run_id).hex.upper()}.json"
        before_hash = slot_hash(journal)
        start = time.monotonic()
        terminate(self.guest)
        interrupted = self.host.wait("authority detects the unexpected guest loss during combat", lambda row:
                                     "原队员已离开" in row.get("run_failure", ""), allow_run_failure=True)
        require(interrupted["safe_room"] == before[0]["safe_room"] and slot_hash(journal) == before_hash,
                "Guest loss advanced or replaced the safe point")
        self.checks["interrupt"] = {"feedback": interrupted["run_failure"],
                                    "detection_seconds": round(time.monotonic() - start, 2),
                                    "preserved_journal": before_hash}
        self.host.stop()

        self.pair("combat_resume", floor_travel=True, expedition_build=True, economy=True)
        self.lobby()
        resumed = self.depart(resume=True)
        for earlier, later in zip(before, resumed):
            require(all(earlier[key] == later[key] for key in ("character", "expedition", "seed", "generation_digest"))
                    and later["current_room"] == before[0]["safe_room"] and earlier["world_run"] != later["world_run"],
                    "Cold recovery did not restore the original party at its saved room")
        read_links(self, "combat_resumed")
        self.checks["recovered_room"] = resumed[0]["safe_room"]
        self.return_party()
        self.report["passed"] = True


class TravelDisconnect(FloorTravel):
    def verify(self):
        baseline = self.profile == (0, 0)
        self.report["scenario"] = "clean_travel" if baseline else "host_exit_on_seamless_travel_start"
        self.report["fixture"] = "Stage a cleared first-floor guardian room; use both real descent votes."
        first = start_chart(self, "travel")
        source = self.host.command("prepare_floor_exit")["recovery"]["exit_room"]
        for probe in (self.host, self.guest):
            self.at_exit(probe, source)
        if not baseline:
            self.host.command("arm_network_travel_exit")
        self.host.command("run_click", "DescendExpedition")
        self.guest.wait("the guest sees the authority's descent vote", lambda row: "深入 1" in row.get("exit_votes", ""))
        start = time.monotonic()
        self.guest.send("run_click", "DescendExpedition")
        intent = None
        if not baseline:
            code = self.host.process.wait(timeout=40)
            require(code == 86, f"The host did not exit at the real seamless travel start: {code}")
            self.host.report["processes"][self.host.role]["exit_code"] = code
            path = self.folder / f"{self.host.role}-travel-interruption.json"
            intent = json.loads(path.read_text(encoding="utf-8-sig"))
            require(intent["expedition"] == first[0]["expedition"] and intent["source_room"] == source
                    and intent["destination_floor"] == 2 and intent["source_revision"] > first[0]["checkpoint_revision"],
                    "The authority did not publish the destination before starting actual travel")
            guest_camp = self.guest.wait("the guest returns to camp after the host connection is lost", lambda row:
                                         is_camp_menu(row)
                                         and "主已离开" in row.get("error", ""), allow_run_failure=True)
            self.checks["interrupt"] = {**intent, "guest_message": guest_camp["error"],
                                        "detection_seconds": round(time.monotonic() - start, 2)}
            self.guest.stop()
            self.pair("travel_resume", floor_travel=True, expedition_build=True, economy=True)
            self.lobby()
            self.guest.command("click", "ReadyRoomButton")
            self.host.wait("the original guest confirms readiness again", lambda row: row.get("start_button_enabled"))
            self.host.command("click", "LobbyExpeditionRecordButton")
            self.host.command("click", "ResumeExpedition")

        host, guest = self.depths(first[0]["safe_room"])
        for earlier, later in zip(first, (host, guest)):
            require(earlier["character"] == later["character"] and earlier["expedition"] == later["expedition"]
                    and earlier["world_run"] != later["world_run"], "Travel changed a participant or reused an old world")
        require(host["generation_digest"] == guest["generation_digest"] and host["seed"] == guest["seed"],
                "The two participants disagree on the recovered floor")
        if intent:
            require(host["seed"] == intent["destination_seed"] and host["checkpoint_revision"] > intent["source_revision"],
                    "Cold travel recovery rerolled the committed destination or failed to publish its entry checkpoint")
        read_links(self, "floor_two")
        self.checks["destination"] = {"seed": host["seed"], "digest": host["generation_digest"],
                                      "host_coins": host["coins"], "guest_coins": guest["coins"]}
        self.return_party()
        self.report["passed"] = True


class SettlementDisconnect(SettlementFaults):
    def verify(self):
        self.report["fixture"] = (
            "Collect a real room reward and vote to extract. Temporarily prevent the guest's first profile write "
            "to reopen the pending receipt in the real lobby. Interrupt the guest after local delivery and before ACK."
        )
        first = start_chart(self, "settlement")
        run_id, guest_id = first[0]["expedition"], first[1]["character"]
        route = self.host.command("economy_route")["recovery"]["route"]
        room = next(row["id"] for row in route if row["role"] == "Combat")
        rest = next(row["id"] for row in route if row["role"] == "Rest")
        baseline = set(self.instances(self.sample(self.host), "drops"))
        self.host.command("economy_move", room)
        self.checks["cleared_waves"] = self.clear_room(room)
        item = self.collect(baseline)
        self.host.command("economy_move", rest)
        for probe in (self.host, self.guest):
            probe.wait("rest room enables the exit vote", lambda row: row.get("current_room") == rest and row.get("can_interact"))

        guest_slot = self.save_path("guest", "LoadSlot_0.json")
        journal = self.save_path("host", f"ExpeditionRun_{UUID(run_id).hex.upper()}.json")
        with block_staging_file(guest_slot):
            self.votes()
            for probe in (self.host, self.guest):
                probe.wait("committed extraction returns both participants to camp", lambda row:
                           is_camp_menu(row) and not row.get("busy"))
            guest_camp = self.guest.wait("the guest sees their pending local receipt warning", lambda row:
                                         WRITE_FAILURE in row.get("error", ""))
            self.checks["guest_first_delivery_warning"] = guest_camp["error"]
            require(not self.stored_item(self.guest, item), "The blocked first delivery unexpectedly wrote the guest item")
        self.guest.command("click", "DismissRoomErrorButton")
        self.lobby()
        self.guest_record()
        read_links(self, "before_ack_disconnect")

        with block_staging_file(journal):
            self.guest.command("click", "ReconcileExpedition")
            self.checks["undelivered_ack_warning"] = self.receipt_error()
            require(self.stored_item(self.guest, item) == [item] and ExpeditionRecovery.observe(self.guest)["ticket_closed"]
                    and not ExpeditionRecovery.observe(self.host, run_id, guest_id)["acknowledged"],
                    "The fixture must interrupt a locally committed receipt with an outstanding ACK")
            start = time.monotonic()
            self.checks["guest_exit_code"] = terminate(self.guest)
        already_delivered = slot_hash(guest_slot)
        self.host.wait("the original open lobby removes its timed-out connection", lambda row:
                       row.get("world") == "RoomLobby" and row.get("players") == ["RecoveryHost"])
        self.checks["detection_seconds"] = round(time.monotonic() - start, 2)
        reconnect_guest(self)
        require(self.guest.read_state().get("character") == guest_id, "The original guest character did not reconnect")
        self.guest_record()
        read_links(self, "settlement_reconnected")
        self.guest.command("click", "ReconcileExpedition")
        self.guest.wait("the original host acknowledges the late confirmation", lambda row: row.get("receipt_confirmed"))
        require(ExpeditionRecovery.observe(self.host, run_id, guest_id)["acknowledged"]
                and self.stored_item(self.guest, item) == [item] and slot_hash(guest_slot) == already_delivered
                and not self.stored_item(self.host, item), "Reconnection did not preserve exactly one party-owned item")
        self.checks["cold_guest_item"] = item
        self.checks["delivered_copies"] = 1
        self.guest.command("click", "BackFromRecord")
        self.guest.command("click", "LeaveRoomButton")
        self.guest.wait("guest returns to their standalone camp", lambda row:
                        is_camp_menu(row) and not row.get("busy"))
        self.guest.stop(through_camp=True)
        self.host.stop()
        self.report["passed"] = True


CASES = {"baseline": TravelDisconnect, "combat": CombatDisconnect,
         "travel": TravelDisconnect, "settlement": SettlementDisconnect}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", required=True, type=Path)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--case", choices=CASES, action="append")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,45}", args.run):
        parser.error("Invalid run identifier")
    args.game_exe = args.game_exe.resolve(strict=True)
    args.timeout, args.smoke = 115, True
    args.interrupted = args.crash_after_commit = args.disconnect = False
    root = ROOT / "Saved/Rooms/Network"
    suite_folder = root / args.run
    suite_folder.mkdir(parents=True, exist_ok=False)
    outcomes = {}
    selected = tuple(dict.fromkeys(args.case or CASES))
    for name in selected:
        trial_args = copy(args)
        trial_args.run = f"{args.run}_{name}"
        folder = root / trial_args.run
        folder.mkdir()
        trial = CASES[name](folder, trial_args)
        trial.profile = (0, 0) if name == "baseline" else (40, 1)
        trial.host.network_emulation = trial.guest.network_emulation = trial.profile
        trial.report.update(case=name, seed=SEED, configured_rtt_ms=2 * trial.profile[0],
                            outgoing_loss_percent=trial.profile[1])
        try:
            trial.verify()
        except Exception as error:
            trial.report["error"] = str(error)
            print(f"{name}: {error}", flush=True)
        else:
            print(f"{name}: passed", flush=True)
        finally:
            ExpeditionRecovery.finish(trial, "network-fault.json")
            outcomes[name] = {"passed": trial.report["passed"], "report": f"{trial_args.run}/network-fault.json"}
    passed = all(case["passed"] for case in outcomes.values())
    comparison = None
    if all(outcomes.get(key, {}).get("passed") for key in ("baseline", "travel")):
        reference = json.loads((root / outcomes["baseline"]["report"]).read_text(encoding="utf-8"))
        recovered = json.loads((root / outcomes["travel"]["report"]).read_text(encoding="utf-8"))
        comparison = reference["checks"]["destination"] == recovered["checks"]["destination"]
        passed = passed and comparison
    (suite_folder / "network-fault-suite.json").write_text(
        json.dumps({"passed": passed, "cases": outcomes, "travel_matches_baseline": comparison},
                   ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    if not passed:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
