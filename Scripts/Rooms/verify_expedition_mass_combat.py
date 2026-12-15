"""Check published PureMass encounter damage, control, and personal rewards."""

import argparse
import re
from pathlib import Path

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT


class MassCombat(ExpeditionRecovery):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.host.profession = "Stander"
        self.guest.profession = "Mage"
        self.report["fixture"] = (
            "Reduce the generated room to three real director-spawned entities using its published type. "
            "Place the party and enemies deterministically. After thaw, target A resumes its real AI melee attack. "
            "Only target A has increased HP for repeated control hits. B and C keep the authored one-hit health."
        )

    def earn_and_install(self):
        elite = self.host.command("prepare_firebolt_encounter", "elite")["recovery"]
        for target in ("target_a", "target_b"):
            self.guest.wait("remote Mage and original FireBolt are ready in the elite room",
                            lambda s: s.get("current_room") == elite["room"] and s.get("firebolt_ready"))
            self.guest.command("cast_firebolt_at", elite[target])
        for probe in (self.host, self.guest):
            probe.wait("the elite kill issued one personal orb", lambda s: s.get("orbs") == 1)
        rest = self.host.command("prepare_build_rest", "earned")["recovery"]["rest_room"]
        for probe in (self.host, self.guest):
            probe.wait("at the live rest desk",
                       lambda s: s.get("current_room") == rest and s.get("can_interact") and s.get("orbs") == 1)
            probe.command("run_click", "SecondProfessionBuild")
            probe.wait("see the profession-specific preview", lambda s: s.get("build_preview"))
            probe.command("run_click", "ConfirmProfessionBuild")
        self.guest.wait("guest unlocked the original slot's ice conversion",
                        lambda s: s.get("bolt_element") == "Ice" and s.get("orbs") == 0)
        self.host.wait("host obtained a real hammer from the desk",
                       lambda s: s.get("hammer_claimed") and s.get("orbs") == 0)
        self.host.command("equip_recovery_weapon")
        self.await_observation(self.host, "the host actually equipped the hammer", lambda s: s.get("working_equipped"))

    @staticmethod
    def mass_state(probe, text, predicate):
        return probe.wait(text, lambda s: s.get("mass_combat") and predicate(s["mass_combat"]))["mass_combat"]

    def press_ice(self, entity):
        self.guest.wait("the same slotted ice bolt is off cooldown", lambda s: s.get("firebolt_ready"))
        self.guest.command("cast_firebolt_at_mass", str(int(entity)))

    def verify(self):
        self.pair("mass", new_profiles=True, expedition_build=True)
        self.lobby()
        host, _ = self.depart()
        self.report["seed"] = host["seed"]
        self.earn_and_install()
        setup = self.host.command("prepare_mass_combat")["recovery"]
        self.report["arena"] = setup
        for probe in (self.host, self.guest):
            probe.wait("the formal party entered the reduced generated room",
                       lambda s: s.get("current_room") == setup["room"])
            probe.command("watch_mass_combat", setup["entities"])
        alive = lambda v: all(v.get(target, {}).get("alive") for target in ("a", "b", "c"))
        before = self.mass_state(self.host, "server registered the three production entries",
                                 lambda v: alive(v) and v["a"]["health"] > setup["type_health"])
        guest_start = self.mass_state(self.guest, "guest received all three entity snapshots", alive)
        require(before["b"]["health"] == before["c"]["health"] == setup["type_health"] == 1,
                f"The attack group did not keep the authored one-hit health: {before}")
        self.checks["production_type_and_three_registered_targets"] = before

        self.press_ice(setup["a"])
        changed = self.mass_state(self.host, "remote FireBolt struck the aimed Mass capsule",
                                  lambda v: not v["a"]["alive"] or v["a"]["health"] < before["a"]["health"])
        require(changed["a"]["alive"] and changed["a"]["ice"] == "Chilled",
                f"The real cast did not give the surviving entity one ice exposure: {changed}")
        self.press_ice(setup["a"])
        frozen = self.mass_state(self.host, "second ice hit froze the same live Mass entity",
                                 lambda v: v["a"].get("ice") == "Frozen")
        guest_frozen = self.mass_state(self.guest, "guest sees the exact entity freeze on its replicated snapshot",
                                       lambda v: v["a"].get("ice") == "Frozen")
        require(frozen["a"]["health"] < changed["a"]["health"]
                and frozen["a"]["speed"] == guest_frozen["a"]["speed"] == 0
                and frozen["a"]["state"] == guest_frozen["a"]["state"] == 0,
                f"Freeze failed to stop the authoritative and replicated entity: {frozen}, {guest_frozen}")
        thaw = self.mass_state(self.host, "frozen Mass entity clears the consumed state",
                               lambda v: v["a"].get("ice") == "None")
        require(thaw["a"]["health"] == frozen["a"]["health"], "Thaw changed entity health")
        self.checks["remote_ice_damages_chills_freezes_and_thaws_the_same_mass_entity"] = {
            "chilled": changed["a"], "frozen": frozen["a"], "guest_frozen": guest_frozen["a"], "thawed": thaw["a"],
        }

        guest_before = self.mass_state(self.guest, "guest sees the Mass thaw", lambda v: v["a"].get("ice") == "None")
        self.host.command("mass_attack_trial", "enable")
        warned_host = self.mass_state(self.host, "the crowd on authority presented an actual melee warning",
                                      lambda v: "health_at_first_warning" in v)
        warned_guest = self.mass_state(self.guest, "the crowd on the Mage client presented the real warning",
                                       lambda v: "health_at_first_warning" in v)
        require(warned_guest["health_at_first_warning"] == guest_before["health"],
                f"The warning did not precede the actual loss of health: {warned_guest}")
        contact = self.mass_state(self.guest, "the same thawed attacker completed its actual AI melee attack",
                                   lambda v: 0 < v["health"] < guest_before["health"])
        self.host.command("mass_attack_trial", "hold")
        self.mass_state(self.guest, "the completed windup cleared the client warning",
                        lambda v: not v.get("warnings"))
        self.checks["the_same_thawed_mass_enemy_warns_on_both_processes_then_hits"] = {
            "host_warning_health": warned_host["health_at_first_warning"],
            "guest_health_when_warned": warned_guest["health_at_first_warning"],
            "guest_health_after_attack": contact["health"],
        }

        self.host.command("stander_aimed_input", setup["hammer_aim"], "hammer")
        hammer = self.mass_state(self.host, "one side swing kills both authored Mass goblins",
                                 lambda v: not v["b"]["alive"] and not v["c"]["alive"]
                                 and v["xp"] >= before["xp"] + 2 * setup["xp_reward"])
        require(hammer["a"]["alive"] and hammer["xp"] - before["xp"] == 2 * setup["xp_reward"]
                and hammer["world_kills"] - before["world_kills"] == 2
                and hammer["authority_deaths"] - before["authority_deaths"] == 2,
                f"The hammer did not own exactly two kills and the expected XP: {hammer}")
        self.checks["one_hammer_swing_credits_two_mass_kills_and_removes_both_lives"] = hammer

        for _ in range(6):
            if not self.host.read_state()["mass_combat"]["a"]["alive"]:
                break
            previous = self.host.read_state()["mass_combat"]["a"]["health"]
            self.press_ice(setup["a"])
            self.mass_state(self.host, "ice once again damaged the same registered entity",
                            lambda v: not v["a"]["alive"] or v["a"]["health"] < previous)
        guest_end = self.mass_state(self.guest, "guest receives the lethal ice cast's XP and removal",
                                    lambda v: not v["a"]["alive"] and v["xp"] >= guest_start["xp"] + setup["xp_reward"])
        final = self.host.wait("the final registered kill actually completes the room", lambda s: s.get("run_exploring"))
        require(guest_end["xp"] - guest_start["xp"] == setup["xp_reward"]
                and guest_end["world_kills"] - guest_start["world_kills"] == 1
                and final["mass_combat"]["xp"] == hammer["xp"]
                and final["mass_combat"]["authority_deaths"] - before["authority_deaths"] == 3
                and all(not guest_end[t]["alive"] for t in ("a", "b", "c")),
                f"Room clear, final replication or individual kill credit disagrees: {guest_end}, {final['mass_combat']}")
        self.checks["guest_gets_only_their_kill_and_clears_the_room_for_the_party"] = guest_end
        self.return_party()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=60)
    parser.add_argument("--game-exe", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = MassCombat(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("mass-combat-validation.json")
    print(f"{len(runner.checks)} PureMass encounter checks passed")


if __name__ == "__main__":
    main()
