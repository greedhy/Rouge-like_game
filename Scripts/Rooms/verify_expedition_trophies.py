"""Verify career-specific guardian trophies, full backpacks, and personal LAN receipts."""

import argparse
import re
from pathlib import Path

from verify_expedition_guardians import Guardians, ROOT, require
from verify_expedition_resume import is_camp_menu


TROPHIES = {
    1: ("UniqueAshenCrown", "UniqueCinderOathBoots"),
    2: ("UniqueAshenPrism", "UniqueStormforgedHelm"),
}


class RegionalTrophies(Guardians):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.report["fixture"] += (
            " Both players claim their respective trophies through the real button. "
            "Fill the guest backpack with real sword-and-shield instances before the second claim, "
            "then equip one to make space for camp redemption after both processes restart."
        )
        self.instances = {}

    @staticmethod
    def observe_trophy(probe, item):
        return probe.command("observe_trophy", item)["recovery"]

    def claim(self, probe, item, deferred):
        revision = probe.read_state()["build_bag"]["revision"]
        probe.command("run_click", "ClaimRegionalTrophy")
        shown = probe.wait(
            f"{item} claim and any new instance are replicated",
            lambda s: s.get("trophy_taken") and s.get("trophy_deferred") == deferred
            and (deferred or s.get("build_bag", {}).get("revision", -1) > revision),
        )
        observed = self.observe_trophy(probe, item)
        require(not observed["saved"] and not observed["pending"] and not observed["veteran"],
                f"{item} or the veteran unlock changed the persistent save before extraction: {observed}")
        working = observed["working"]
        if deferred:
            require(not working, f"Reserved {item} should not be in the full backpack: {observed}")
        else:
            require(len(working) == 1 and re.fullmatch(r"[0-9A-Fa-f]{32}", working[0])
                    and int(working[0], 16) != 0, f"Expected one real instance of {item}: {observed}")
            self.instances[item] = working
        return shown["trophy_name"]

    def encounter(self, floor, class_name, down_name):
        room = super().encounter(floor, class_name, down_name)
        mage_item, stander_item = TROPHIES[floor]
        if floor == 2:
            for probe, previous in zip((self.host, self.guest), TROPHIES[1]):
                observed = self.observe_trophy(probe, previous)
                require(observed["working"] == self.instances[previous] and not observed["saved"],
                        f"Travel changed the working instance of {previous}: {observed}")
            self.checks["descent_preserves_both_first_floor_instances"] = True
            self.host.command("run_click", "PreviewExtraction")
            preview = self.host.wait("preview reminds the host to claim the second-floor trophy",
                                     lambda s: "尚未领取本层赏格" in s.get("run_message", ""))
            require(preview["trophy_name"] in preview["run_message"],
                    "The unclaimed reward reminder should identify the player's trophy")
            self.checks["extraction_manifest_reminds_the_player_before_leaving_a_trophy"] = preview["run_message"]

        mage_name = self.claim(self.host, mage_item, deferred=False)
        if floor == 2:
            self.host.command("fill_build_bag")
            full = self.guest.wait("the guest has a full replicated backpack",
                                   lambda s: s.get("build_bag", {}).get("free") == 0)
        stander_name = self.claim(self.guest, stander_item, deferred=(floor == 2))

        for probe, wrong_item in ((self.host, stander_item), (self.guest, mage_item)):
            observed = self.observe_trophy(probe, wrong_item)
            require(not observed["working"] and not observed["saved"] and not observed["pending"],
                    f"{probe.profession} received another career's {wrong_item}: {observed}")
        self.checks[f"floor_{floor}_claims_follow_own_career"] = {
            mage_item: mage_name,
            stander_item: stander_name,
        }

        self.guest.command("repeat_trophy_claim")
        self.guest.wait("repeat request was rejected by the authority",
                        lambda s: "个人首领赏格已经领取" in s.get("run_message", ""))
        duplicate = self.observe_trophy(self.guest, stander_item)
        require(duplicate["working"] == self.instances.get(stander_item, []),
                f"A replay changed the number or identity of {stander_item}: {duplicate}")
        self.checks[f"floor_{floor}_authority_rejects_a_repeated_claim"] = True

        if floor == 2:
            self.guest.command("run_click", "PreviewExtraction")
            preview = self.guest.wait("the guest sees the carry-out manifest",
                                      lambda s: "若现在撤离" in s.get("run_message", ""))["run_message"]
            require(stander_name in preview and "远征手册" in preview,
                    f"The pre-extraction manifest omitted the reserved trophy and redemption point: {preview}")
            self.host.command("run_click", "PreviewExtraction")
            host_preview = self.host.wait("the host sees a personal carry-out manifest",
                                           lambda s: "若现在撤离" in s.get("run_message", "")
                                           and "尚未领取本层赏格" not in s["run_message"])["run_message"]
            require(stander_name not in host_preview and "待领取的首领赏格" not in host_preview,
                    f"The guest's pending trophy leaked into the host's manifest: {host_preview}")
            self.checks["extraction_manifest_explains_where_to_redeem_owned_reservation"] = preview
            self.guest.command("equip_build_shield")
            self.guest.wait("the guest equips a sword-and-shield to free one slot",
                            lambda s: s.get("build_bag", {}).get("free") == 1
                            and s["build_bag"]["equipped_shield"] == full["build_bag"]["first_shield"])
        return room

    def verify(self):
        self.run_route()
        helm = TROPHIES[2][1]
        self.host.stop()
        self.guest.stop()
        self.pair("trophy_readback", floor_travel=True)
        for index, probe in enumerate((self.host, self.guest)):
            for items in TROPHIES.values():
                for item in items:
                    owner = items[index] == item
                    observed = self.observe_trophy(probe, item)
                    require(observed["saved"] == (self.instances.get(item, []) if owner else [])
                            and observed["pending"] == (owner and item == helm) and observed["veteran"],
                            f"Invalid settlement for {probe.profession} and {item}: {observed}")
        self.checks["cold_readback_keeps_three_items_one_reservation_and_two_unlocks"] = self.instances.copy()

        self.guest.command("click", "ExpeditionGuideButton")
        self.guest.command("click", "CollectDeferredTrophies")
        collected = self.observe_trophy(self.guest, helm)
        require(len(collected["saved"]) == 1 and int(collected["saved"][0], 16) != 0
                and not collected["pending"], f"Camp redemption did not convert the reservation: {collected}")
        self.guest.stop()
        self.guest.start("guest_redeemed", "guest", floor_travel=True)
        self.guest.command("open_character")
        self.guest.wait("the original guest returned to camp", is_camp_menu)
        self.guest.command("click", "ExpeditionGuideButton")
        self.guest.send("click", "CollectDeferredTrophies")
        denied = self.guest.wait("the guide does not expose a second collection",
                                 lambda s: s.get("last_id") == self.guest.command_id)
        require(denied["command_error"] == "Button missing or disabled: CollectDeferredTrophies",
                "The guide still allows the already collected trophy to be redeemed")
        require(self.observe_trophy(self.guest, helm) == collected,
                "The redeemed trophy or its receipt changed after another process restart")
        self.checks["camp_redeems_the_trophy_once_and_persists_its_instance"] = collected
        self.host.stop()
        self.guest.stop()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=65)
    parser.add_argument("--game-exe", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = RegionalTrophies(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("regional-trophy-validation.json")
    print(f"{len(runner.checks)} regional trophy and guardian checks passed")


if __name__ == "__main__":
    main()
