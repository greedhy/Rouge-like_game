"""Test LAN exit voting, server travel and cold recovery of a committed floor handoff."""

import argparse
import json
import re
from pathlib import Path

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT, is_camp_menu


class FloorTravel(ExpeditionRecovery):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.crash_after_commit = args.crash_after_commit
        self.interrupted = args.interrupted or self.crash_after_commit
        self.disconnect = args.disconnect
        self.report["scenario"] = ("host_crash_after_commit" if self.crash_after_commit else
                                   "disconnect" if self.disconnect else
                                   "interrupted_handoff" if self.interrupted else "live_travel")
        self.report["fixture"] = "Place both players in a cleared first-floor guardian room with distinct working balances."

    @staticmethod
    def at_exit(probe, room):
        return probe.wait("player can interact with the cleared guardian exit",
                          lambda s: s.get("floor") == 1 and s.get("current_room") == room
                          and s.get("can_interact"))

    def depths(self, entrance):
        states = []
        for probe, net_mode, expected_coins in ((self.host, 2, 31), (self.guest, 3, 47)):
            state = probe.wait("the new floor restored the local participant and balance",
                               lambda s: s.get("world") == "L_RoguelikeRun" and s.get("net_mode") == net_mode
                               and s.get("floor") == 2 and s.get("generation_ready")
                               and s.get("generation_participants") == 2 and s.get("run_exploring")
                               and s.get("current_room") == entrance and s.get("coins") == expected_coins)
            states.append(state)
        return states

    def verify(self):
        self.pair("source", new_profiles=True, floor_travel=True)
        self.lobby()
        first_host, first_guest = self.depart()
        entrance = first_host["safe_room"]
        room = self.host.command("prepare_floor_exit")["recovery"]["exit_room"]
        self.at_exit(self.host, room)
        guest_at_exit = self.at_exit(self.guest, room)
        original_round = guest_at_exit["vote_round"]
        self.host.command("run_click", "DescendExpedition")
        self.guest.command("run_click", "ExtractExpedition")
        for probe in (self.host, self.guest):
            probe.wait("split votes remain visible and nobody travels",
                       lambda s: s.get("floor") == 1 and "深入 1 · 撤离 1" in s.get("exit_votes", ""))
        self.checks["split_vote_keeps_both_players_on_floor_one"] = True
        if self.disconnect:
            self.guest.stop()
            failed = self.host.wait("the host observed the guest disconnect",
                                    lambda s: "原队员已离开" in s.get("run_failure", ""), allow_run_failure=True)
            require(failed["floor"] == 1 and failed["safe_room"] == entrance,
                    "Guest disconnect changed the floor or last committed safe point")
            require(failed["vote_round"] > original_round and "可重新选择" not in failed.get("exit_votes", ""),
                    "Guest disconnect left the old round active on the host")
            self.checks["disconnect_retires_votes_and_keeps_the_entry_checkpoint"] = True
            self.host.stop()
            self.report["passed"] = True
            return

        self.host.command("move_exit_guest", "far")
        self.host.wait("stepping away resets the exit round",
                       lambda s: s.get("vote_round", -1) > original_round and "上次表决已结束" in s.get("exit_votes", ""))
        self.host.command("move_exit_guest", "near")
        self.at_exit(self.guest, room)
        self.guest.command("old_exit_vote", str(original_round))
        self.guest.wait("the server rejected the stale vote",
                        lambda s: "旧表决已结束" in s.get("run_message", ""))
        self.checks["leaving_the_exit_invalidates_stale_votes"] = True

        if self.interrupted:
            intent = self.host.command("stage_floor_handoff")["recovery"]
            require(intent["source_room"] == room, "The handoff did not save the cleared source room")
            self.checks["destination_was_committed_before_travel"] = intent
            if self.crash_after_commit:
                # Kill only the host started by this run, before it sends travel or a normal return.
                process = self.host.process
                process.kill()
                code = process.wait(timeout=30)
                require(code != 0, "The forced host termination exited normally")
                self.host.report["processes"][self.host.role]["exit_code"] = code
                disconnected = self.guest.wait("guest returns to camp after losing the host",
                                               is_camp_menu,
                                               allow_run_failure=True)
                self.checks["host_termination_cancels_the_connection"] = {
                    "exit_code": code, "guest_world": disconnected["world"],
                }
                self.guest.stop()
            else:
                self.return_party()
            self.pair("handoff_resume", floor_travel=True)
            self.lobby()
            self.guest.command("click", "ReadyRoomButton")
            self.host.wait("remote ready confirmation reached host", lambda s: s.get("start_button_enabled"))
            self.host.command("click", "LobbyExpeditionRecordButton")
            self.host.command("click", "ResumeExpedition")
        else:
            self.host.command("run_click", "DescendExpedition")
            self.guest.wait("there is exactly one new vote after the stale request",
                            lambda s: "深入 1 · 撤离 0" in s.get("exit_votes", ""))
            self.guest.command("run_click", "DescendExpedition")
            intent = None
            self.checks["only_unanimous_current_round_triggers_travel"] = True

        host, guest = self.depths(entrance)
        require(host["generation_digest"] == guest["generation_digest"], "The floor-two manifests disagree")
        for state, source in ((host, first_host), (guest, first_guest)):
            require(state["character"] == source["character"] and state["expedition"] == source["expedition"],
                    "Character or expedition changed across the handoff")
            require(state["world_run"] != source["world_run"], "New floor reused the source world-run ID")
        expected_revision = intent["source_revision"] if intent else first_host["checkpoint_revision"]
        require(host["checkpoint_revision"] > expected_revision and host["safe_room"] == entrance,
                "The new entry checkpoint did not replace the source checkpoint")
        if intent:
            require(host["seed"] == intent["destination_seed"], "Cold resume rerolled the committed destination")
        self.checks["new_floor_entered_with_the_same_party_and_balances"] = {
            "floor": host["floor"], "seed": host["seed"], "safe_room": host["safe_room"],
            "generation_digest": host["generation_digest"], "revision": host["checkpoint_revision"],
            "host_coins": host["coins"], "guest_coins": guest["coins"],
        }
        self.return_party()
        self.report["passed"] = True

    def finish(self):
        super().finish("floor-travel-validation.json")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    scenario = parser.add_mutually_exclusive_group()
    scenario.add_argument("--interrupted", action="store_true")
    scenario.add_argument("--disconnect", action="store_true")
    scenario.add_argument("--crash-after-commit", action="store_true")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--game-exe", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = FloorTravel(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish()
    print(f"{len(runner.checks)} floor-travel checks passed: {folder / 'floor-travel-validation.json'}")


if __name__ == "__main__":
    main()
