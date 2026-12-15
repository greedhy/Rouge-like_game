"""Verify the remote Stander's authored melee direction, damage, and default counter."""

import argparse
import re
from pathlib import Path

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT


class StanderCombat(ExpeditionRecovery):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.guard = args.guard
        self.report["scenario"] = "default_sword_shield_counter" if self.guard else "equipped_hammer"
        self.report["fixture"] = ("Place two stationary one-hit encounter enemies to the side of the "
                                  "remote Stander. The guard scenario submits controlled enemy contact "
                                  "through the shared damage path when the real guard opens.")

    def equip_hammer(self):
        rest = self.host.command("prepare_build_rest")["recovery"]["rest_room"]
        self.guest.wait("guest has a personal orb at the rest service",
                        lambda s: s.get("current_room") == rest and s.get("can_interact") and s.get("orbs") == 1)
        self.guest.command("run_click", "SecondProfessionBuild")
        self.guest.command("run_click", "ConfirmProfessionBuild")
        self.guest.wait("the real exchange delivered the paid hammer",
                        lambda s: s.get("hammer_claimed") and s.get("orbs") == 0)
        self.guest.command("equip_recovery_weapon")
        self.await_observation(self.guest, "the instance was equipped from the working backpack",
                               lambda s: s.get("working_equipped") and s.get("working_count") == 1)
        self.checks["hammer_is_earned_and_equipped_through_the_formal_paths"] = True

    def verify(self):
        self.pair("stander", new_profiles=True, expedition_build=True)
        self.lobby()
        host, _ = self.depart()
        self.report["seed"] = host["seed"]
        if not self.guard:
            self.equip_hammer()
        mode = "guard" if self.guard else "hammer"
        arena = self.host.command("prepare_stander_combat", mode)["recovery"]
        self.guest.wait("remote Stander reached the generated combat room",
                        lambda s: s.get("current_room") == arena["room"] and s.get("local_stander"))
        self.guest.command("stander_aimed_input", arena["aim"], mode)
        state = self.host.wait("the authority ended the real weapon action",
                               lambda s: s.get("stander_combat", {}).get("ended")
                               or s.get("stander_combat", {}).get("error"))
        result = state["stander_combat"]
        require(not result["error"] and result["activations"] == 1,
                f"Expected one actual activation of the equipped action: {result}")
        if self.guard:
            require(result["parried"] and result["guard_loss"] == 0 and result["guard_closed"],
                    f"Sword_Shield did not parry and clear the real guard: {result}")
            require(result["correct_montage"] and result["a_hits"] == 1,
                    f"The confirmed parry did not play the real counter and hit the aimed attacker: {result}")
            self.checks["default_sword_shield_set_parries_and_runs_the_real_counter"] = result
        else:
            require(result["correct_montage"] and result["forward_y"] > 0.88
                    and result["a_hits"] == 1 and result["b_hits"] == 1,
                    f"Guest pointer did not turn the real hammer strike into both side targets: {result}")
            self.checks["remote_mouse_aim_hits_two_real_targets_once_in_one_hammer_swing"] = result
        expected = arena["montage"]
        for probe, perspective in ((self.guest, "owner"), (self.host, "remote")):
            probe.wait("the actual montage replicated to " + perspective,
                       lambda s: f"{perspective}:{expected}" in s.get("stander_montages", ()))
        self.checks["same_authored_montage_is_visible_to_caster_and_teammate"] = expected
        self.return_party()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--guard", action="store_true")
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
    runner = StanderCombat(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("stander-combat-validation.json")
    print(f"{len(runner.checks)} Stander combat checks passed")


if __name__ == "__main__":
    main()
