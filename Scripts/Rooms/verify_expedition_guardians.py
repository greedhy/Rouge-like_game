"""Exercise both published guardian encounters and their exits in one LAN expedition."""

import argparse
import re
from pathlib import Path

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT, is_camp_menu


class Guardians(ExpeditionRecovery):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.seed = getattr(args, "seed", None)
        self.report["fixture"] = (
            "Place the real party inside the generated guardian rooms to trigger the full authored wave. "
            "Hold the adds during the warning and lower the guest to 1 HP. Use the StoneGolem AI and stage "
            "the authored first Grux combo with the same controlled victim. "
            "Use normal lethal damage to clear the required adds, an actual slotted FireBolt to finish the boss, "
            "and the real party votes for descent and extraction."
        )

    def lobby(self):
        if self.seed is not None:
            self.host.command("economy_chart", str(self.seed))
        super().lobby()

    @staticmethod
    def guardian_state(probe, description, predicate):
        state = probe.wait(description, lambda s: s.get("guardian_probe") and predicate(s["guardian_probe"]))
        return state["guardian_probe"]

    def encounter(self, floor, class_name, down_name):
        setup = self.host.command("enter_guardian")["recovery"]
        for probe in (self.host, self.guest):
            probe.wait(f"floor {floor}: participant entered the generated guardian room",
                       lambda s: s.get("current_room") == setup["room"])
            probe.command("watch_guardian")
        initial = self.guardian_state(self.host, "production spawn queue drained and the actual boss exists",
                                      lambda v: v["wave_ready"])
        self.guest.wait("the same actor class replicated to the guest",
                        lambda s: class_name in s.get("guardian_probe", {}).get("class", ""))
        roster = self.host.command("stage_guardian_duel")["recovery"]
        require(class_name in roster["boss_class"] and initial["class"] == roster["boss_class"]
                and roster["actor_targets"] == 3 + roster["guards"] and roster["mass_targets"] == 50
                and abs(roster["boss_max_health"] - roster["expected_boss_health"]) < 0.01,
                f"The live roster does not match the published floor's guardian and guards: {roster}")
        self.checks[f"floor_{floor}_published_guardian_and_full_wave_spawn"] = roster

        if floor == 2:
            # The full room may already have used the combo on entry. Retry through the original cooldown gate.
            for _ in range(32):
                if self.host.command("try_grux_combo")["recovery"]["activated"]:
                    break
            else:
                raise AssertionError("Grux never accepted the authored combo against the staged guest")
        victim = self.guardian_state(self.guest, "a real guardian hit downs the nearby guest and names its source",
                                     lambda v: v["downed"] and down_name in v["down_cause"])
        host = self.guardian_state(self.host, "the outside player sees a real warning and guardian montage",
                                   lambda v: v["footprint"] and v["montages"])
        observer = self.guardian_state(self.guest, "the guest also observes the real warning and montage",
                                       lambda v: v["footprint"] and v["montages"])
        shared_montages = sorted(set(host["montages"]) & set(observer["montages"]))
        require(bool(shared_montages) and not host["downed"] and host["health"] >= roster["outside_health"]
                and not host["legacy_pulse"] and not observer["legacy_pulse"],
                f"Expected a native warning and montage with the outside player untouched: {host}, {observer}")
        self.checks[f"floor_{floor}_native_attack_and_owned_down_state"] = {
            "down_source": victim["down_cause"], "shared_montages": shared_montages,
            "host_health": host["health"], "guest_health": victim["health"],
        }

        finisher = self.host.command("prepare_guardian_finisher")["recovery"]
        require(finisher["required_adds_killed"] == roster["guards"] + roster["mass_targets"],
                "Scripted lethal damage must resolve only the authored required adds")
        self.host.wait("the original FireBolt slot is ready to finish the boss", lambda s: s.get("firebolt_ready"))
        self.host.command("cast_firebolt_at", finisher["point"])
        final = self.guardian_state(self.host, "the real kill clears the wave and commits the guardian checkpoint",
                                    lambda v: v["victory"] and v["encounter_retired"]
                                    and v.get("saved_room") == setup["room"])
        revived = self.guardian_state(self.guest, "the guest revives on the normal clear and sees victory",
                                      lambda v: v["victory"] and not v["downed"] and v["health"] > 0)
        self.checks[f"floor_{floor}_real_finishing_cast_revives_the_guest_and_saves_the_exit"] = {
            "exit": final["saved_room"], "revision": final["saved_revision"], "revived_health": revived["health"],
        }
        self.host.command("gather_guardian_exit")
        for probe in (self.host, self.guest):
            probe.wait("clear and gathering enabled the real exit button",
                       lambda s: s.get("current_room") == setup["room"] and s.get("can_interact"))
        return setup["room"]

    def run_route(self):
        self.pair("guardians", new_profiles=True, floor_travel=True, expedition_build=True,
                  economy=self.seed is not None)
        self.lobby()
        first, _ = self.depart(chart=self.seed is not None)
        self.report["floor_1_seed"] = first["seed"]
        require(self.seed is None or first["seed"] == self.seed, "The published first floor did not use the selected seed")
        self.encounter(1, "BP_StoneGolemElite_C", "石魔守卫")
        for probe in (self.host, self.guest):
            probe.command("run_click", "DescendExpedition")
        next_floor = []
        for probe in (self.host, self.guest):
            next_floor.append(probe.wait("both original members arrived on the same new floor",
                                         lambda s: s.get("expedition") == first["expedition"]
                                         and s.get("floor") == 2 and s.get("generation_ready")
                                         and s.get("run_exploring") and s.get("generation_participants") == 2))
        host, guest = next_floor
        require(host["generation_digest"] == guest["generation_digest"]
                and host["world_run"] != first["world_run"], "The real exit did not build a coherent new floor")
        self.report["floor_2_seed"] = host["seed"]
        self.checks["actual_workshop_exit_travels_with_both_original_members"] = {
            "seed": host["seed"], "layout": host["generation_digest"],
        }

        last = self.encounter(2, "BP_GruxBoss_C", "Grux")
        for probe in (self.host, self.guest):
            probe.command("run_click", "ExtractExpedition")
        for probe in (self.host, self.guest):
            probe.wait("successful extraction returned the entire party to camp",
                       is_camp_menu)
        receipt = self.host.command("read_guardian_settlement", first["expedition"])["recovery"]
        require(receipt["extracted"] and receipt["floor"] == 2 and receipt["safe_room"] == last,
                f"Successful second-floor extraction did not persist the final outcome: {receipt}")
        self.checks["actual_depths_exit_persists_the_successful_extraction"] = receipt

    def verify(self):
        self.run_route()
        self.host.stop()
        self.guest.stop()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=55)
    parser.add_argument("--seed", type=int)
    parser.add_argument("--game-exe", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = Guardians(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("guardian-route-validation.json")
    print(f"{len(runner.checks)} guardian route checks passed")


if __name__ == "__main__":
    main()
