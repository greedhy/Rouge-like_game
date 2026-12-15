"""Verify the actual camp objectives and the three resident rescues with independent LAN characters."""

import argparse
import re
from pathlib import Path

from verify_expedition_economy import EconomyRun
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT, ResumeProbe, is_camp_menu


class OnboardingRun(EconomyRun):
    def __init__(self, folder, args):
        super().__init__(folder, args, seed=None, veteran=False)
        self.report["fixture"] = (
            "Start from two fresh profiles without a camp record or resident unlocks. Use existing encounter "
            "fixtures for room movement and lethal damage. Use the actual lobby, resident HUD actions, "
            "safe-point resume, exit votes, and camp service pages."
        )

    def objective(self, probe, *phrases):
        state = probe.wait(
            f"{probe.profession} camp objective contains {phrases}",
            lambda s: is_camp_menu(s) and not s.get("busy")
            and all(phrase in s.get("camp_objective", "") for phrase in phrases),
        )
        return state["camp_objective"]

    def action(self, probe, phrase):
        return probe.wait(f"{probe.profession} has the usable resident action {phrase}",
                          lambda s: phrase in s.get("resident_action", ""))["resident_action"]

    def open_expedition(self, resume=False):
        self.lobby()
        return self.depart(resume)[0]

    def room(self, layout, role):
        return next(room for room in layout["route"] if room["role"] == role and not room["bounty"])

    def clear_room(self, layout, room):
        balances = [probe.read_state()["coins"] for probe in self.members]
        self.go(room)
        self.clear(room, layout, balances)

    def wait_camp(self):
        for probe in self.members:
            probe.wait("the actual return travel brings the member to camp",
                       lambda s: is_camp_menu(s) and not s.get("busy"))

    def extract(self, rest):
        self.go(rest)
        for probe in self.members:
            probe.command("run_click", "ExtractExpedition")
        self.wait_camp()

    def verify(self):
        self.pair("fresh", new_profiles=True, floor_travel=True, expedition_build=True, economy=True)
        require(all("camp_objective" in probe.read_state() for probe in self.members),
                "Fresh camp did not present a visible objective")
        self.checks["initial_objective"] = {
            probe.profession: self.objective(probe, "找回绘图师", "第一间普通战斗房") for probe in self.members
        }
        initial = self.open_expedition()
        layout = self.host.command("economy_route")["recovery"]
        require(all(not probe.read_state().get("resident_action") for probe in self.members),
                "Rescue is available before the first combat room is cleared")
        first = self.room(layout, "Combat")
        self.clear_room(layout, first)
        self.checks["cartographer_action_at_cleared_room"] = {
            probe.profession: self.action(probe, "找回绘图师") for probe in self.members
        }
        self.guest.command("run_click", "ResidentQuest")
        for probe in self.members:
            self.action(probe, "帮助在场队友")

        self.host.command("run_click", "AskToLeaveExpedition")
        self.host.command("run_click", "ConfirmLeaveExpedition")
        self.wait_camp()
        self.checks["active_expedition_precedes_next_resident"] = {
            "host": self.objective(self.host, "原队友", "远征记录"),
            "guest": self.objective(self.guest, "原房主", "远征记录"),
        }
        notice = self.guest.read_state().get("error", "")
        require("安全点已保留" in notice, f"The guest return notice incorrectly reports the active run: {notice}")
        self.guest.command("click", "DismissRoomErrorButton")
        self.checks["guest_return_notice_points_to_resume"] = notice
        resumed = self.open_expedition(resume=True)
        require(resumed["expedition"] == initial["expedition"] and resumed["current_room"] == first["id"],
                "The suggested resume did not restore the original expedition and safe point")
        self.extract(self.room(layout, "Rest"))
        self.checks["smith_objective_after_first_extraction"] = {
            probe.profession: self.objective(probe, "找回锻造师", "精英房") for probe in self.members
        }

        self.open_expedition()
        layout = self.host.command("economy_route")["recovery"]
        rest = self.room(layout, "Rest")
        self.go(rest)
        require(all(not probe.read_state().get("resident_action") for probe in self.members),
                "The forge can be opened before earning the key")
        self.clear_room(layout, self.room(layout, "Elite"))
        self.go(rest)
        self.checks["smith_action_after_elite_clear"] = {
            probe.profession: self.action(probe, "工房钥匙") for probe in self.members
        }
        self.host.command("run_click", "ResidentQuest")
        self.host.wait("host used only their own key", lambda s: not s.get("resident_action"))
        self.action(self.guest, "工房钥匙")
        self.guest.command("run_click", "ResidentQuest")
        self.guest.wait("guest used their own key", lambda s: not s.get("resident_action"))
        self.extract(rest)
        self.checks["tutor_objective_after_second_extraction"] = {
            probe.profession: self.objective(probe, "找回符文导师", "用水", "冻结") for probe in self.members
        }

        self.open_expedition()
        layout = self.host.command("economy_route")["recovery"]
        rest = self.room(layout, "Rest")
        self.go(rest)
        for probe in self.members:
            for text in ("注水", "冻结", "符文导师交谈"):
                self.action(probe, text)
                probe.command("run_click", "ResidentQuest")
            probe.wait("that player finished the tutor rescue", lambda s: not s.get("resident_action"))
        self.extract(rest)
        self.checks["post_rescue_objective"] = {
            probe.profession: self.objective(probe, "第二层", "悬赏勘测") for probe in self.members
        }
        for probe in self.members:
            probe.stop()
        self.pair("cold", floor_travel=True, expedition_build=True, economy=True)
        for probe in self.members:
            require(self.objective(probe, "第二层", "悬赏勘测") == self.checks["post_rescue_objective"][probe.profession],
                    "Reopening the same profile changed the camp objective")
            probe.command("click", "CampTutor")
            probe.command("click", "TrackRuneRecipe")
            probe.stop()
        self.checks["restarted_characters_keep_unlocks_and_can_use_tutor"] = True
        self.report["passed"] = True


def verify_solo(probe):
    def start(role):
        probe.start(role, "host", floor_travel=True, expedition_build=True, economy=True)

    def objective(phrase):
        state = probe.wait(f"solo camp objective contains {phrase}",
                           lambda s: is_camp_menu(s) and not s.get("busy")
                           and phrase in s.get("camp_objective", ""))
        return state["camp_objective"]

    start("solo_fresh")
    probe.command("create_character", "OnboardingSolo", probe.profession)
    probe.report["checks"]["solo_initial_objective"] = objective("找回绘图师")
    probe.command("click", "SinglePlayerButton")
    first = probe.ready("solo_initial_safe_point")
    probe.command("run_click", "AskToLeaveExpedition")
    probe.command("run_click", "ConfirmLeaveExpedition")
    probe.report["checks"]["solo_resume_objective"] = objective("从「远征记录」继续本次远征")
    probe.stop(through_camp=True)

    start("solo_cold")
    probe.command("open_character")
    require(objective("最近的安全点") == probe.report["checks"]["solo_resume_objective"],
            "Restarting the solo character changed the saved-run objective")
    probe.command("click", "ExpeditionRecordButton")
    probe.command("click", "ResumeExpedition")
    resumed = probe.ready("solo_restored_safe_point")
    require(all(first[key] == resumed[key] for key in ("character", "expedition", "seed", "safe_room")),
            "The solo resume objective did not lead to the original saved run")
    probe.stop()
    probe.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=60)
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--solo", action="store_true", help="Check standalone camp guidance and cold resume")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    if args.solo:
        probe = ResumeProbe(folder, args.run, args.game_exe, args.rhi, args.timeout, "Stander")
        try:
            verify_solo(probe)
        except Exception as error:
            probe.report["error"] = str(error)
            raise
        finally:
            probe.finish()
        print(f"{len(probe.report['checks'])} solo onboarding checks passed")
        return
    runner = OnboardingRun(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("onboarding-validation.json")
    print(f"{len(runner.checks)} camp onboarding checks passed")


if __name__ == "__main__":
    main()
