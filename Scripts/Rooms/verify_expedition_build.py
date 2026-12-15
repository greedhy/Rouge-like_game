"""Check rest-room previews and personal profession rewards in a two-process LAN expedition."""

import argparse
import re
from pathlib import Path

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT, is_camp_menu


class ExpeditionBuild(ExpeditionRecovery):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.dual_mage = args.dual_mage
        self.live_firebolt = args.live_firebolt
        self.solo_elements = args.solo_elements
        self.live_elements = args.live_elements or self.solo_elements
        if self.dual_mage or self.live_firebolt or self.live_elements:
            self.guest.profession = "Mage"
        self.report["party"] = ["Mage", self.guest.profession]
        self.report["fixture"] = ("Place both participants at a generated rest service point. "
                                  "Grant each the same elite-room receipt twice.")
        if self.live_firebolt:
            self.report["fixture"] = ("Place the two real players and two stationary one-hit Actor enemies "
                                      "in each selected generated encounter. Normal death and room completion "
                                      "award the elite orb. The guest uses the existing FireBolt input slot.")
        if self.live_elements:
            self.report["fixture"] = ("Use a generated elite room for earned orbs, then two stationary, "
                                      "high-health Actor enemies in a normal generated room for repeated hits. "
                                      "Both Mages install at the real rest desk and cast from the real FireBolt slot.")
        if self.solo_elements:
            self.report["party"] = ["Mage"]
            self.report["fixture"] = ("Start a fresh solo expedition, earn the elite orb, and test successive "
                                      "ice impacts on a stationary high-health Actor in a generated combat room.")

    @staticmethod
    def click(probe, name):
        return probe.command("run_click", name)

    @staticmethod
    def at_desk(probe, room):
        return probe.wait("personal orb at the rest service point",
                          lambda s: s.get("current_room") == room and s.get("can_interact") and s.get("orbs") == 1)

    def read_commit_events(self):
        return self.host.command("read_build_commit")["recovery"]["events"]

    def verify_weapon_transaction(self):
        self.host.command("fill_build_bag")
        full = self.guest.wait("Stander's inventory is actually full",
                               lambda s: s.get("build_bag", {}).get("free") == 0
                               and s["build_bag"]["first_shield"])
        self.host.command("watch_build_commit", "inventory")
        self.click(self.guest, "SecondProfessionBuild")
        self.guest.wait("guest sees a hammer preview", lambda s: s.get("build_preview"))
        self.click(self.guest, "ConfirmProfessionBuild")
        refused = self.guest.wait("server rejects the full backpack",
                                  lambda s: "请腾出一格" in s.get("run_message", ""))
        require(refused["orbs"] == 1 and refused["spent_orbs"] == 0 and not refused["hammer_claimed"]
                and refused["rune_revision"] == full["rune_revision"] and refused["build_bag"] == full["build_bag"]
                and not self.read_commit_events(),
                "A failed reward changed the balance, the backpack, or published a commit")
        self.checks["full_backpack_keeps_orb_and_does_not_publish_an_inventory_commit"] = True

        self.click(self.guest, "SecondProfessionBuild")
        preview = self.guest.wait("guest opens the preview before equipping a shield", lambda s: s.get("build_preview"))
        self.guest.command("equip_build_shield")
        equipped = self.guest.wait("equipping the original shield frees a slot during preview",
                                   lambda s: s.get("build_bag", {}).get("equipped_shield")
                                   == full["build_bag"]["first_shield"] and s["build_bag"]["free"] == 1)
        require(equipped["build_preview"] and equipped["orbs"] == 1, "Changing gear committed a preview")
        self.host.command("watch_build_commit", "inventory")
        self.click(self.guest, "ConfirmProfessionBuild")
        received = self.guest.wait("guest receives one hammer in the newly freed slot",
                                   lambda s: s.get("hammer_claimed") and s["build_bag"]["hammers"] == 1)
        hammer = received["build_bag"]["hammer"]
        events = self.read_commit_events()
        require(hammer and received["orbs"] == 0 and received["spent_orbs"] == 1
                and received["build_bag"]["free"] == 0 and len(events) == 1
                and events[0]["hammer_claimed"] and events[0]["spent"] == 1 and events[0]["orbs"] == 0
                and events[0]["rune_revision"] == received["rune_revision"]
                and events[0]["bag"]["hammer"] == hammer,
                f"Inventory observers saw an incomplete paired reward commit: {events}")
        self.checks["gear_change_during_preview_reuses_the_current_free_slot"] = events[0]

        self.guest.command("old_build_confirmation", str(preview["rune_revision"]), "hammer")
        duplicate = self.guest.wait("the original confirmation cannot be replayed",
                                    lambda s: "改装已发生变化" in s.get("run_message", ""))
        require(duplicate["rune_revision"] == received["rune_revision"]
                and duplicate["spent_orbs"] == 1 and duplicate["build_bag"] == received["build_bag"]
                and self.read_commit_events() == events,
                "A duplicate confirmation published another commit or duplicated the weapon")
        self.checks["duplicate_weapon_confirmation_does_not_duplicate_instance_or_charge"] = True
        return received["build_bag"]

    def verify_mixed_party(self, room):
        mage = self.at_desk(self.host, room)
        stander = self.at_desk(self.guest, room)
        require(mage["can_modify_firebolt"] and not stander["can_modify_firebolt"],
                "The formal Mage firebolt and Stander weapon option were not separated")
        self.checks["duplicate_elite_receipt_does_not_add_an_orb"] = True

        self.click(self.host, "SafeRoomRune")
        preview = self.host.wait("Mage sees a chain preview", lambda s: s.get("build_preview"))
        require(preview["rune_revision"] == mage["rune_revision"] and preview["orbs"] == 1
                and not preview["firebolt_chain"], "Opening a Mage preview changed the formal rune")
        self.click(self.host, "CancelProfessionBuild")
        cancelled = self.host.wait("Mage preview closed", lambda s: not s.get("build_preview"))
        require(cancelled["orbs"] == 1 and cancelled["spent_orbs"] == 0
                and cancelled["rune_revision"] == mage["rune_revision"], "Cancelling the preview charged the Mage")
        self.checks["mage_preview_and_cancel_do_not_charge"] = True

        self.host.command("watch_build_commit", "recipe")
        self.click(self.host, "SafeRoomRune")
        self.click(self.host, "ConfirmProfessionBuild")
        installed = self.host.wait("server compiled and applied chain",
                                   lambda s: s.get("firebolt_chain") and s.get("orbs") == 0)
        require(installed["spent_orbs"] == 1 and "下次从原有技能键" in installed["run_message"],
                "The production recipe did not commit one successful install")
        chain = self.host.command("observe_build_recipe", "host")["recovery"]
        require(chain["delivery"] == "Propagation.Sequential" and chain["max_targets"] == 3,
                "The confirmed modification did not replace the formal delivery node")
        events = self.read_commit_events()
        require(len(events) == 1 and events[0]["chain"] and events[0]["spent"] == 1 and events[0]["orbs"] == 0
                and events[0]["rune_revision"] == installed["rune_revision"],
                f"Recipe observers saw an intermediate install state: {events}")
        self.checks["confirm_installs_the_formal_recipe_and_charges_once"] = chain
        self.checks["recipe_install_publishes_once_with_paid_rune_state"] = events[0]

        confirmed_bag = self.verify_weapon_transaction()

        self.host.command("watch_build_commit", "recipe")
        self.click(self.host, "SafeRoomRune")
        self.click(self.host, "ConfirmProfessionBuild")
        removed = self.host.wait("Mage chain removed", lambda s: not s.get("firebolt_chain"))
        require(removed["rune_revision"] > installed["rune_revision"]
                and removed["orbs"] == 0 and removed["spent_orbs"] == installed["spent_orbs"]
                and not removed["hammer_claimed"], "Removal refunded an orb or affected another profession")
        self.host.command("old_build_confirmation", str(installed["rune_revision"]))
        rejected = self.host.wait("server rejected older confirmation",
                                  lambda s: "改装已发生变化" in s.get("run_message", ""))
        require(rejected["orbs"] == 0 and not rejected["firebolt_chain"], "An older preview changed the Mage loadout")
        original = self.host.command("observe_build_recipe", "host")["recovery"]
        require(original["delivery"] == "Delivery.ProjectileAwait" and original["element"] == "Original",
                "Removing propagation did not restore the original FireBolt delivery")
        events = self.read_commit_events()
        require(len(events) == 1 and not events[0]["chain"] and events[0]["spent"] == 1 and events[0]["orbs"] == 0
                and events[0]["rune_revision"] == removed["rune_revision"],
                f"Recipe observers saw an intermediate removal state: {events}")
        self.checks["removal_restores_native_delivery_without_refund_and_retires_old_confirmations"] = original

        self.return_party()
        self.pair("resumed_weapon", expedition_build=True)
        self.lobby()
        host, _ = self.depart(resume=True)
        require(host["safe_room"] == room, "The confirmed weapon did not persist at the rest-room checkpoint")
        restored = self.guest.wait("guest recovered the same weapon, worn shield and receipt",
                                   lambda s: s.get("hammer_claimed") and s.get("spent_orbs") == 1
                                   and s.get("orbs") == 0 and s.get("current_room") == room
                                   and s.get("build_bag", {}).get("hammers") == 1
                                   and s["build_bag"]["equipped_shield"])
        items = restored["build_bag"]
        for key in ("hammer", "hammers", "equipped_shield", "free"):
            require(items[key] == confirmed_bag[key], f"The rest checkpoint changed weapon state: {key}")
        self.checks["cold_resume_preserves_the_exact_redeemed_and_equipped_instances"] = items
        self.return_party()

    def verify_recipe_conflict(self, room):
        self.host.command("build_delivery_conflict", "add")
        competing = self.host.command("observe_build_recipe", "host")["recovery"]
        require(competing["delivery"] == "Propagation.Forked", "The competing formal source was not installed")
        before = self.at_desk(self.host, room)
        self.host.command("watch_build_commit", "recipe")
        self.click(self.host, "SafeRoomRune")
        self.click(self.host, "ConfirmProfessionBuild")
        rejected = self.host.wait("conflicting delivery is rejected",
                                  lambda s: "配方与这项改装冲突" in s.get("run_message", ""))
        require(rejected["orbs"] == 1 and rejected["spent_orbs"] == 0 and not rejected["firebolt_chain"]
                and rejected["rune_revision"] == before["rune_revision"] and not self.read_commit_events(),
                "A failed recipe compile modified the orb balance or published a change")
        require(self.host.command("observe_build_recipe", "host")["recovery"] == competing,
                "Rejecting a conflicting purchase changed the active formal recipe")
        self.checks["competing_formal_sources_preserve_orb_and_last_accepted_graph"] = True
        self.host.command("build_delivery_conflict", "remove")

    def verify_dual_mage(self, room):
        for probe in (self.host, self.guest):
            require(self.at_desk(probe, room)["can_modify_firebolt"], "This character did not learn FireBolt")
        self.verify_recipe_conflict(room)
        for probe, choice in ((self.host, "SafeRoomRune"), (self.guest, "SecondProfessionBuild")):
            self.click(probe, choice)
            probe.wait("preview before payment", lambda s: s.get("build_preview") and s.get("orbs") == 1)
            self.click(probe, "ConfirmProfessionBuild")
            probe.wait("confirmation paid exactly once", lambda s: s.get("orbs") == 0 and s.get("spent_orbs") == 1)
        chain = self.host.command("observe_build_recipe", "host")["recovery"]
        ice = self.host.command("observe_build_recipe", "guest")["recovery"]
        require(chain["delivery"] == "Propagation.Sequential" and chain["max_targets"] == 3
                and abs(chain["jump_delay"] - 0.15) < 0.001 and chain["jump_radius"] == 500
                and chain["element"] == "Original", "The host recipe did not keep FireBolt's original element")
        require(ice["delivery"] == "Delivery.ProjectileAwait" and ice["element"] == "Ice",
                "The guest recipe incorrectly inherited propagation or did not convert to ice")
        self.checks["two_mages_keep_distinct_compiled_recipes"] = {"host": chain, "guest": ice}

        self.return_party()
        self.pair("resumed_build", expedition_build=True)
        self.lobby()
        host, guest = self.depart(resume=True)
        require(host["safe_room"] == room and guest["current_room"] == room,
                "Cold resume did not restore the same rest room")
        self.host.wait("owner got the restored chain and personal balance",
                       lambda s: s.get("firebolt_chain") and s.get("spent_orbs") == 1 and s.get("orbs") == 0)
        self.guest.wait("remote owner got the restored ice and personal balance",
                        lambda s: s.get("bolt_element") == "Ice" and not s.get("firebolt_chain")
                        and s.get("spent_orbs") == 1 and s.get("orbs") == 0)
        for who, before in (("host", chain), ("guest", ice)):
            after = self.host.command("observe_build_recipe", who)["recovery"]
            require(after == before, f"Cold resume compiled a different {who} recipe")
        self.checks["cold_resume_recreates_both_formal_recipes_and_personal_balances"] = True
        self.return_party()

    def firebolt_trial(self, role, chained, caster=None):
        caster = caster or self.guest
        setup = self.host.command("prepare_firebolt_encounter", role)["recovery"]
        starting = caster.wait("caster reached the encounter with FireBolt available",
                               lambda s: s.get("current_room") == setup["room"] and s.get("firebolt_ready"))
        caster.command("cast_firebolt_at", setup["target_a"])
        if chained:
            state = self.host.wait("both real targets took damage from a single cast",
                                   lambda s: s.get("firebolt_trace", {}).get("b_hits", 0) >= 1)
        else:
            state = self.host.wait("only the first target took damage",
                                   lambda s: s.get("firebolt_trace", {}).get("seconds_since_a", 0) >= 0.8)
        trace = state["firebolt_trace"]
        require(trace["a_hits"] == 1 and trace["b_hits"] == int(chained),
                f"Expected one first hit and only the configured follow-up hit: {trace}")
        require(trace["activations"] == 1 and trace["montages"] == 1
                and trace["mana_debits"] == 1 and trace["mana_paid"] > 0,
                f"Expected one activation, one windup montage and one resource debit: {trace}")
        if chained:
            require(trace["b_at"] - trace["a_at"] >= 0.13, f"The second hit arrived before the jump delay: {trace}")
        else:
            self.cast_element(caster, setup["target_b"])
        self.host.wait("enemy deaths completed the room", lambda s: s.get("run_exploring"))
        return {"room": setup["room"], "input_slot": starting["firebolt_slot"], **trace}

    def verify_live_firebolt(self):
        self.checks["original_firebolt_hits_only_aimed_target"] = self.firebolt_trial("elite", chained=False)
        for probe in (self.host, self.guest):
            probe.wait("normal elite completion granted one personal orb", lambda s: s.get("orbs") == 1)
        rest = self.host.command("prepare_build_rest", "earned")["recovery"]["rest_room"]
        self.at_desk(self.guest, rest)
        self.click(self.guest, "SafeRoomRune")
        self.guest.wait("guest can preview their earned upgrade", lambda s: s.get("build_preview") and s.get("orbs") == 1)
        self.click(self.guest, "ConfirmProfessionBuild")
        self.guest.wait("guest installed chain in the normal rest room", lambda s: s.get("firebolt_chain") and s.get("orbs") == 0)
        host = self.host.wait("host retains their own unspent reward", lambda s: s.get("orbs") == 1)
        require(not host["firebolt_chain"], "The guest's installation affected the other Mage")
        self.checks["elite_death_awarded_personal_orbs_and_guest_installed_through_hud"] = True

        trace = self.firebolt_trial("combat", chained=True)
        before = self.checks["original_firebolt_hits_only_aimed_target"]
        require(trace["input_slot"] == before["input_slot"] and abs(trace["mana_paid"] - before["mana_paid"]) < 0.01,
                "Propagation changed the assigned slot or the original mana cost")
        self.checks["one_remote_cast_hits_a_then_b_at_the_original_mana_cost"] = trace

        self.host.command("prepare_build_rest", "earned")
        self.guest.wait("can return to the same rest service point",
                        lambda s: s.get("current_room") == rest and s.get("can_interact"))
        self.click(self.guest, "SafeRoomRune")
        self.click(self.guest, "ConfirmProfessionBuild")
        self.guest.wait("chain is removed with no refund",
                        lambda s: not s.get("firebolt_chain") and s.get("orbs") == 0 and s.get("spent_orbs") == 1)
        removed = self.firebolt_trial("combat", chained=False)
        require(removed["input_slot"] == before["input_slot"] and abs(removed["mana_paid"] - before["mana_paid"]) < 0.01,
                "Removing propagation changed the assigned slot or the original mana cost")
        self.checks["removing_chain_restores_original_real_hit"] = removed
        self.return_party()

    @staticmethod
    def elemental_target(probe, target, description, predicate):
        state = probe.wait(description, lambda s: predicate(s.get("firebolt_elements", {}).get(target, {})))
        return state["firebolt_elements"][target]

    def cast_element(self, caster, position):
        caster.wait("the original FireBolt input is ready", lambda state: state.get("firebolt_ready"))
        caster.command("cast_firebolt_at", position)

    def water_ice_reaction(self, encounter, before):
        self.cast_element(self.host, encounter["target_a"])
        wet = self.elemental_target(self.host, "a", "water bolt wounds and wets the first Actor",
                                    lambda t: t.get("exposure") == "Wet")
        require(0 < wet["health"] < before["a"]["health"] and not wet["frozen"],
                f"Water impact did not leave a living wet target: {wet}")
        self.cast_element(self.guest, encounter["target_a"])
        frozen = self.elemental_target(self.host, "a", "guest's ice converts wet into freeze",
                                       lambda t: t.get("exposure") == "Frozen")
        # Ice state can be readable a frame before a cold Niagara system starts locally.
        host_effect = self.elemental_target(self.host, "a", "host sees frost while the enemy is still frozen",
                                            lambda t: t.get("frozen") and t.get("frost_visible"))
        observed = self.elemental_target(self.guest, "a", "guest sees frost while the enemy is still frozen",
                                         lambda t: t.get("frozen") and t.get("frost_visible"))
        require(0 < frozen["health"] < wet["health"] and frozen["movement_disabled"]
                and frozen["animation_rate"] == 0 and observed["animation_rate"] == 0,
                f"The reaction did not freeze a living enemy on both processes: {frozen}, {observed}")
        self.checks["water_and_ice_from_different_players_freeze_the_same_actual_victim"] = {
            "wet": wet, "frozen": frozen, "host_effect": host_effect, "guest": observed,
        }

    def verify_live_elements(self):
        solo = self.solo_elements
        caster = self.host if solo else self.guest
        participants = (self.host,) if solo else (self.host, self.guest)
        original = self.firebolt_trial("elite", chained=False, caster=caster)
        rest = self.host.command("prepare_build_rest", "earned")["recovery"]["rest_room"]
        choices = [(caster, "SecondProfessionBuild", "Ice", "host" if solo else "guest")]
        if not solo:
            choices.insert(0, (self.host, "FirstProfessionBuild", "Water", "host"))
        hints = {}
        for probe, button, element, role in choices:
            self.at_desk(probe, rest)
            self.click(probe, button)
            preview = probe.wait("real rest station previews the elemental conversion",
                                 lambda s: s.get("build_preview") and s.get("orbs") == 1)
            hint = preview.get("build_preview_text", "")
            words = ("潮湿", "冻僵", "冻结") if element == "Water" else ("移动", "攻击", "停止行动")
            require(all(word in hint for word in words),
                    f"The {element} choice did not explain the control and reaction in the visible preview: {hint!r}")
            hints[role] = hint
            self.click(probe, "ConfirmProfessionBuild")
            probe.wait(f"the owner accepted {element} and paid once",
                       lambda s: s.get("bolt_element") == element and s.get("orbs") == 0
                       and s.get("spent_orbs") == 1 and not s.get("firebolt_chain"))
            graph = self.host.command("observe_build_recipe", role)["recovery"]
            require(graph["delivery"] == "Delivery.ProjectileAwait" and graph["element"] == element,
                    f"Expected the same delivery and the matching element in {role}'s production graph: {graph}")
        self.checks["earned_orbs_pay_for_formal_conversions_matching_the_visible_preview"] = hints

        encounter = self.host.command("prepare_firebolt_encounter", "elemental")["recovery"]
        for probe in participants:
            probe.wait("assigned combat slot and generated normal room are ready",
                       lambda s: s.get("current_room") == encounter["room"] and s.get("firebolt_ready")
                       and s.get("firebolt_slot") == original["input_slot"])
            probe.command("watch_firebolt_elements", encounter["target_a"], encounter["target_b"])
        both_targets = self.host.wait("both living targets are visible before first cast",
                                      lambda s: {"a", "b"} <= s.get("firebolt_elements", {}).keys())
        before = both_targets["firebolt_elements"]

        if not solo:
            self.water_ice_reaction(encounter, before)
        self.cast_element(caster, encounter["target_b"])
        chilled = self.elemental_target(self.host, "b", "chill reduces real movement after hit reaction",
                                        lambda t: t.get("exposure") == "Chilled" and t["max_walk_speed"] > 0)
        require(0 < chilled["health"] < before["b"]["health"]
                and 0 < chilled["move_rate"] < 1 and 0 < chilled["attack_rate"] < 1
                and abs(chilled["max_walk_speed"] - chilled["move_rate"] * before["b"]["max_walk_speed"]) < 0.01,
                f"Chill failed to alter the current combat parameters: {chilled}")
        self.cast_element(caster, encounter["target_b"])
        repeat = self.elemental_target(self.host, "b", "a repeat ice hit converts chill into freeze",
                                       lambda t: t.get("exposure") == "Frozen")
        require(0 < repeat["health"] < chilled["health"] and repeat["movement_disabled"],
                f"The second hit did not freeze the same living target: {repeat}")
        thawed = self.elemental_target(self.host, "b", "thaw clears consumed state and restores movement",
                                       lambda t: t.get("exposure") == "None" and not t["movement_disabled"]
                                       and t["animation_rate"] > 0)
        client_thawed = self.elemental_target(caster, "b", "caster sees thaw and frost cleanup",
                                              lambda t: t.get("animation_rate", 0) > 0 and
                                              not t["frozen"] and not t["frost_visible"])
        require(not thawed["frost_visible"] and thawed["move_rate"] == thawed["attack_rate"] == 1,
                f"Thaw kept modifiers or effects: {thawed}")
        self.checks["two_ice_casts_slow_freeze_and_restore_a_living_actor"] = {
            "chilled": chilled, "frozen": repeat, "thawed": thawed, "caster_thawed": client_thawed,
        }
        if not solo:
            self.elemental_target(self.host, "a", "the first victim has thawed",
                                  lambda t: t.get("exposure") == "None")
            self.cast_element(self.guest, encounter["target_a"])
            first_ice = self.elemental_target(self.host, "a", "ice can start the pair on a dry target",
                                              lambda t: t.get("exposure") == "Chilled")
            self.cast_element(self.host, encounter["target_a"])
            last_water = self.elemental_target(self.host, "a", "water also freezes an already chilled target",
                                               lambda t: t.get("exposure") == "Frozen")
            require(0 < last_water["health"] < first_ice["health"] and last_water["movement_disabled"],
                    f"The reverse water and ice reaction failed: {last_water}")
            self.checks["ice_first_then_water_also_freezes"] = last_water

        state = self.host.read_state()
        trace = state["firebolt_trace"]
        casts = 2 if solo else 4
        require(trace["activations"] == trace["montages"] == trace["mana_debits"] == casts
                and trace["a_hits"] == (0 if solo else 4) and trace["b_hits"] == 2
                and abs(trace["mana_paid"] - casts * original["mana_paid"]) < 0.01,
                f"Conversion changed the FireBolt activation, windup, cost or hit count: {trace}")
        self.checks["ice_keeps_one_animation_and_one_payment_per_existing_slot_activation"] = trace

        results = {}
        expected_systems = ["NS_FrostFan_Projectile"]
        if not solo:
            expected_systems.append("NS_Ripple_Ring")
        for probe in participants:
            systems = probe.read_state()["firebolt_elements"]["flight_systems"]
            require(all(any(name in path for path in systems) for name in expected_systems),
                    f"{probe.role} did not see the actual elemental flight systems: {systems}")
            results[probe.role] = systems
        self.checks["each_process_observes_the_expected_flight_systems"] = results
        if solo:
            self.host.command("run_click", "AskToLeaveExpedition")
            self.host.command("run_click", "ConfirmLeaveExpedition")
            self.host.wait("returned to camp", is_camp_menu)
            self.host.stop()
        else:
            self.return_party()

    def verify(self):
        if self.solo_elements:
            # The authoring probe uses the existing isolated authority profile even in standalone.
            self.host.start("solo_elements", "host", expedition_build=True)
            self.host.command("create_character", "ElementalSolo", "Mage")
            self.host.wait("new Mage opened camp", is_camp_menu)
            self.host.command("click", "SinglePlayerButton")
            host = self.ready(self.host, 0, 1)
        else:
            self.pair("build", new_profiles=True, expedition_build=True)
            self.lobby()
            host, _ = self.depart()
        self.report["seed"] = host["seed"]
        if self.live_elements:
            self.verify_live_elements()
        elif self.live_firebolt:
            self.verify_live_firebolt()
        else:
            room = self.host.command("prepare_build_rest")["recovery"]["rest_room"]
            if self.dual_mage:
                self.verify_dual_mage(room)
            else:
                self.verify_mixed_party(room)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    scenario = parser.add_mutually_exclusive_group()
    scenario.add_argument("--dual-mage", action="store_true")
    scenario.add_argument("--live-firebolt", action="store_true")
    scenario.add_argument("--live-elements", action="store_true")
    scenario.add_argument("--solo-elements", action="store_true")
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
    runner = ExpeditionBuild(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("profession-build-validation.json")
    print(f"{len(runner.checks)} profession-build checks passed")


if __name__ == "__main__":
    main()
