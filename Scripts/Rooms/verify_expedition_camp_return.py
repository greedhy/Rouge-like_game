"""Compare a LAN camp return during combat with a genuine team wipe."""

import argparse
import re
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT, is_camp_menu


class CampReturn(ExpeditionRecovery):
    def enter_combat(self):
        self.pair("battle", new_profiles=True, floor_travel=True, expedition_build=True, economy=True)
        self.host.command("economy_chart", str(1551627514))
        self.lobby()
        participants = self.depart(chart=True)
        self.checks["entry_safe_point"] = {
            key: participants[0][key] for key in ("expedition", "seed", "generation_digest", "safe_room")
        }

        layout = self.host.command("economy_route")["recovery"]
        room = next(room for room in layout["route"] if room["role"] == "Combat")
        self.host.command("economy_move", room["id"])
        self.host.wait("host is in the authored combat room", lambda s: s.get("current_room") == room["id"])
        return participants

    def verify(self):
        initial, initial_guest = self.enter_combat()
        safe_point = self.checks["entry_safe_point"]
        self.host.command("run_click", "AskToLeaveExpedition")

        end = time.monotonic() + self.timeout
        with ThreadPoolExecutor(max_workers=2) as executor:
            while time.monotonic() < end:
                host = executor.submit(self.host.command, "economy_player")
                guest = executor.submit(self.guest.command, "economy_player")
                host_health = host.result()["recovery"]["health"]
                guest_health = guest.result()["recovery"]["health"]
                self.checks["combat_health"] = {"host": host_health, "guest": guest_health}
                if host_health <= 0 and guest_health > 0:
                    break
            else:
                raise TimeoutError("The encounter did not down the host while the guest remained alive")

        self.host.command("run_click", "ConfirmLeaveExpedition")
        for probe in (self.host, self.guest):
            probe.wait("combat return reaches camp without a failed settlement",
                       is_camp_menu)
        guest_camp = self.guest.wait("the guest sees the safe-point notice",
                                     lambda s: "最近的安全点已保留" in s.get("error", ""))
        self.checks["guest_camp_notice"] = guest_camp["error"]
        self.guest.command("click", "DismissRoomErrorButton")
        for probe in (self.host, self.guest):
            probe.stop(through_camp=True)
        log = (self.folder / "host_battle.log").read_text(encoding="utf-8-sig", errors="replace")
        require("DungeonRun Failed:" not in log, "The host logged a failed expedition during the return")
        self.checks["both_returned_to_camp"] = True

        self.pair("resume")
        self.lobby()
        resumed, guest = self.depart(resume=True)
        for state, source in ((resumed, initial), (guest, initial_guest)):
            require(state["character"] == source["character"] and state["world_run"] != source["world_run"],
                    "The original character did not enter a fresh world during cold resume")
            require(state["current_room"] == safe_point["safe_room"] and all(
                state.get(key) == safe_point[key] for key in ("expedition", "seed", "generation_digest")
            ), "Cold resume did not restore the original expedition at its entry safe point")
        # Entering the encounter commits the last safe room once, immediately before the wave starts.
        require(resumed["checkpoint_revision"] == initial["checkpoint_revision"] + 1,
                "The checkpoint must retain exactly the pre-combat save revision")
        self.checks["both_resumed_original_safe_point"] = {
            **safe_point, "checkpoint_revision": resumed["checkpoint_revision"],
        }
        self.return_party()
        self.report["passed"] = True

    def verify_team_wipe(self):
        self.enter_combat()
        for probe in (self.host, self.guest):
            failed = probe.wait("authored combat ended in a true defeat",
                                lambda s: s.get("run_failure"), allow_run_failure=True)
            require(failed["run_failure"] == "AllPlayersDown", "The normal team wipe did not settle")
            probe.send("observe_recovery")
            observed = probe.wait("defeat receipt reached the original character",
                                  lambda s: s.get("last_id") == probe.command_id
                                  and s.get("recovery", {}).get("ticket_closed"), allow_run_failure=True)
            self.checks[f"{probe.profession}_defeat_receipt"] = observed["recovery"]["ticket_closed"]
        self.host.stop()
        self.guest.stop()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--team-wipe", action="store_true")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = CampReturn(folder, args)
    runner.report["fixture"] = ("Allow the authored encounter to down both players." if args.team_wipe else
                                "Return to camp when the authored encounter downs only the host.")
    try:
        if args.team_wipe:
            runner.verify_team_wipe()
        else:
            runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("camp-return-validation.json")
    print(f"LAN combat scenario passed: {folder / 'camp-return-validation.json'}")


if __name__ == "__main__":
    main()
