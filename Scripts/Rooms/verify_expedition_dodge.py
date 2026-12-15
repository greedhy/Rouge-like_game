"""Verify authoritative dodge windows and per-player feedback in a real LAN expedition."""

import argparse
import re
from pathlib import Path

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT


class ExpeditionDodge(ExpeditionRecovery):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.host.profession = "Stander"
        self.guest.profession = "Mage"
        self.report["party"] = ["Stander", "Mage"]
        self.report["fixture"] = ("Stage a generated combat room with a stationary real enemy and two real "
                                  "players. Inject timed contact through the existing enemy hit adapter "
                                  "with a fixed damage and debuff effect.")

    def trial(self, participant, timing):
        dodger = self.guest if participant == "guest" else self.host
        partner = self.host if participant == "guest" else self.guest
        dodger.wait("fixed input has recovered from cooldown", lambda s: s.get("dodge_ready"))
        self.host.command("arm_dodge_trial", participant, timing)
        dodger.command("press_fixed_dodge")
        result = self.host.wait("server confirmed the dodge ended",
                                lambda s: s.get("dodge_trace", {}).get("ended")
                                or s.get("dodge_trace", {}).get("error"))
        trace = result["dodge_trace"]
        require(not trace["error"] and trace["activations"] == 1 and not trace["time_changed"],
                f"Expected one authoritative dodge and normal world/partner time: {trace}")
        if timing == "normal":
            require(abs(trace["duration"] - trace["recovery"]) < 0.09 and trace["hit_age"] < 0,
                    f"Ordinary dodge did not keep its full recovery: {trace}")
        else:
            require(trace["target_loss"] == 0 and trace["target_debuffs"] == 0
                    and trace["partner_loss"] > 0 and trace["partner_debuffs"] > 0,
                    f"The real hit was not correctly limited to the non-dodging teammate: {trace}")
        if timing == "late":
            require(trace["perfect_window"] <= trace["hit_age"] < trace["invulnerability"]
                    and abs(trace["duration"] - trace["recovery"]) < 0.09,
                    f"Immunity outside the perfect window incorrectly changed recovery: {trace}")
        if timing != "perfect":
            owner_view = dodger.command("read_dodge_hud")
            require(not owner_view["dodge_notice"] and owner_view["run_message"] == self.room_message,
                    "An ordinary or late-window dodge displayed perfect feedback")
            trace["notice_shown"] = False
        if timing == "perfect":
            require(0 <= trace["hit_age"] < trace["perfect_window"]
                    and abs(trace["duration"] - trace["move_duration"]) < 0.085
                    and trace["duration"] < trace["recovery"] - 0.025,
                    f"The confirmed perfect hit did not shorten the dodger's recovery: {trace}")
            require(trace["owner_message"] == self.room_message,
                    f"Perfect dodge overwrote the authoritative room message: {trace['owner_message']}")
            owner_view = dodger.wait("owner HUD has the transient perfect dodge notice",
                                     lambda s: s.get("dodge_notice"))
            require(owner_view["run_message"] == self.room_message, "Perfect dodge overwrote the local room message")
            partner_view = partner.command("read_dodge_hud")
            require(not partner_view["dodge_notice"] and partner_view["run_message"] == self.room_message,
                    "The teammate received someone else's perfect dodge notice")
            after = dodger.wait("personal notice expired", lambda s: not s.get("dodge_notice"))
            require(after["run_message"] == self.room_message, "Notice expiry changed the unrelated message")
            trace["notice_shown"] = True
            trace["partner_notice_shown"] = False
            trace["notice_expired"] = True
        return trace

    def verify(self):
        self.pair("dodge", new_profiles=True, expedition_build=True)
        self.lobby()
        host, _ = self.depart()
        self.report["seed"] = host["seed"]
        arena = self.host.command("prepare_dodge_arena")["recovery"]
        self.room_message = arena["room_message"]
        for probe in (self.host, self.guest):
            probe.wait("actual player reached the combat room with the fixed dodge",
                       lambda s: s.get("current_room") == arena["room"] and s.get("dodge_ready"))
        self.checks["remote_mage_ordinary_roll"] = self.trial("guest", "normal")
        self.checks["remote_mage_late_hit_has_immunity_without_shorter_recovery"] = self.trial("guest", "late")
        self.checks["remote_mage_perfect_hit_gives_only_owner_feedback"] = self.trial("guest", "perfect")
        self.checks["listen_stander_perfect_hit_gives_only_owner_feedback"] = self.trial("host", "perfect")
        self.return_party()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--game-exe", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = ExpeditionDodge(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("dodge-validation.json")
    print(f"{len(runner.checks)} dodge checks passed")


if __name__ == "__main__":
    main()
