"""Earn a class pattern and forge kit, craft from the actual supplies and bring the result on a solo expedition."""

import argparse
import re
from pathlib import Path

from verify_expedition_quests_solo import SoloQuests
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


PATTERNS = {"Mage": "NoviceScholarRobe", "Stander": "NoviceIronMail"}
MATERIALS = ("NoviceIronBoots", "NoviceJadeRing")


def inventory(rows):
    """Track identity and affixes independently of slot order. Never collapse duplicate instances."""
    result = {row["instance"]: row for row in rows}
    require(len(result) == len(rows) and all(re.fullmatch(r"[a-fA-F0-9]{32}", key) and int(key, 16)
                                             for key in result), f"Invalid or duplicate inventory instances: {rows}")
    return result


class ForgeSupplies(SoloQuests):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.host.profession = args.profession
        self.host.report["profession"] = args.profession
        self.pattern = PATTERNS[args.profession]
        self.report.update(mode="forge_supplies", profession=args.profession, fixture=(
            "New standalone profile. Use the economy probe to reposition and clear actual encounters. "
            "Unlock residents, earn marks, redeem supplies, withdraw, craft and depart via actual UI controls. "
            "Select the visible forge dropdown entries by instance. Compare saved and live backpack data."
        ))

    def bag(self, working=False):
        operation = "route_read" if working else "route_saved"
        return inventory(self.host.command(operation)["recovery"]["bag"])

    def open_supplies(self, marks, runs):
        self.host.command("click", "CampQuests")
        balance = self.balance(self.host, marks, runs, False, runs)
        self.host.command("click", "CampSuppliesButton")
        return balance

    def close_supplies(self, marks, runs):
        self.host.command("click", "SuppliesBack")
        balance = self.balance(self.host, marks, runs, False, runs)
        self.host.command("click", "QuestBack")
        return balance

    def preview_pattern(self, expected):
        self.host.command("click", "SuppliesClassPattern")
        hint = self.host.command("layout_widgets", "SuppliesFeedback")["recovery"].get("SuppliesFeedback", {})
        title = "学者法袍" if self.host.profession == "Mage" else "铁卫锁甲"
        require(hint.get("fits") and all(part in hint.get("text", "") for part in (title, "3 枚印记", expected)),
                f"Missing or clipped class pattern preview: {hint}")
        return hint["text"]

    def earn_marks(self):
        """Earn three marks before rescuing the smith, then another two on the next expedition."""
        p = self.host
        p.command("click", "SinglePlayerButton")
        first = p.ready("survey")
        layout = p.command("economy_route")["recovery"]
        self.floors.append(layout)
        roads = [room for room in layout["route"] if room["role"] == "Combat" and not room["bounty"]]
        require(len(roads) >= 2, "The first expedition needs two ordinary combat rooms")
        self.clear_room(layout, roads[0])
        self.action(p, "找回绘图师")
        p.command("run_click", "ResidentQuest")
        self.clear_room(layout, roads[1])
        self.clear_room(layout, self.room(layout, "Elite"))
        self.progress(p, 2, 0, 1, "未接取", 3)
        self.extract(self.room(layout, "Rest"))
        self.objective(p, "找回锻造师")
        self.checks["survey"] = first
        self.open_supplies(3, 1)
        self.checks["smith_requirement"] = self.preview_pattern("救回锻造师")
        self.require_disabled(p, "SuppliesConfirm")
        self.checks["locked_without_smith"] = self.close_supplies(3, 1)

        second = self.clear_elite("smith", 1)
        require(first["expedition"] != second["expedition"], "Rescue reused the previous expedition")
        rest = self.room(self.floors[-1], "Rest")
        self.go(rest)
        self.action(p, "工房钥匙")
        p.command("run_click", "ResidentQuest")
        p.wait("smith rescued", lambda s: not s.get("resident_action"))
        p.command("run_click", "ExtractExpedition")
        self.wait_camp()
        self.objective(p, "找回符文导师")

    def purchase(self):
        p = self.host
        before = self.bag()
        self.checks["before_purchase"] = self.open_supplies(5, 2)
        self.checks["class_offer"] = self.preview_pattern("兑换后剩余 2 枚印记")
        self.capture("pattern-preview")
        p.command("click", "SuppliesConfirm")
        self.require_disabled(p, "SuppliesConfirm")
        self.checks["pattern_purchased"] = self.close_supplies(2, 2)
        self.open_supplies(2, 2)
        self.checks["already_known"] = self.preview_pattern("已经学会")
        self.require_disabled(p, "SuppliesConfirm")
        p.command("click", "SuppliesForgeKit")
        p.command("click", "SuppliesConfirm")
        self.require_disabled(p, "SuppliesConfirm")
        self.capture("kit-in-storage")
        self.checks["kit_purchased"] = self.close_supplies(0, 2)
        require(self.bag() == before, "A warehouse purchase changed the carried inventory before withdrawal")
        p.stop(through_camp=True)
        self.launch_solo("warehouse")
        require(self.bag() == before, "A cold restart transferred the kit automatically")
        self.checks["storage_cold"] = self.open_supplies(0, 2)
        return before

    def withdraw(self, before):
        current = before
        materials = {}
        for _ in MATERIALS:
            self.host.command("click", "SuppliesTakeAll")
            received = self.bag()
            additions = received.keys() - current.keys()
            require(len(additions) == 1 and all(received.get(k) == v for k, v in current.items()),
                    f"Expected exactly one new equipment instance: {current} -> {received}")
            instance, = additions
            item = received[instance]
            require(item["quantity"] == 1 and item["item_level"] == 1 and item["rarity"] not in ("", "None"),
                    f"Invalid material: {item}")
            materials[item["definition"]] = item
            current = received
        require(set(materials) == {"BackpackItem:" + name for name in MATERIALS}, f"Wrong kit: {materials}")
        self.require_disabled(self.host, "SuppliesTakeAll")
        self.close_supplies(0, 2)
        self.checks["withdrawn"] = materials
        return [materials["BackpackItem:" + name]["instance"] for name in MATERIALS]

    def craft(self, before, ingredients):
        p = self.host
        p.command("click", "CampForge")
        self.checks["forge_selection"] = p.command("forge_select", ",".join([*ingredients, self.pattern]))["recovery"]
        self.capture("forge-inputs")
        p.command("click", "ConfirmSmithCraft")
        saved = self.bag()
        new = saved.keys() - before.keys()
        require(len(new) == 1 and not (set(ingredients) & saved.keys())
                and all(saved.get(k) == v for k, v in before.items()),
                f"Crafting did not replace exactly the two withdrawn items: {saved}")
        instance, = new
        item = saved[instance]
        require(item["definition"] == "BackpackItem:" + self.pattern and item["quantity"] == 1
                and item["item_level"] == 1 and item["rarity"] not in ("", "None"), f"Wrong result: {item}")
        self.checks["crafted"] = item
        p.command("click", "BackFromForge")
        p.stop(through_camp=True)
        return saved

    def bring_to_next_run(self, saved):
        p = self.host
        self.launch_solo("crafted")
        require(self.bag() == saved, "Crafted inventory changed across a cold restart")
        p.command("click", "SinglePlayerButton")
        self.checks["next_expedition"] = p.ready("carry_in")
        observed = self.bag(working=True)
        require(observed == saved, f"Actual working backpack changed the crafted instance: {saved} -> {observed}")
        self.checks["working_inventory"] = observed
        layout = p.command("economy_route")["recovery"]
        self.floors.append(layout)
        self.clear_room(layout, self.room(layout, "Elite"))
        rest = self.room(layout, "Rest")
        self.go(rest)
        for phrase in ("注水", "冻结", "符文导师交谈"):
            self.action(p, phrase)
            p.command("run_click", "ResidentQuest")
        p.wait("tutor rescued", lambda s: not s.get("resident_action"))
        self.extract(rest)
        require(self.bag() == saved, "Successful extraction modified or duplicated the crafted inventory")
        self.checks["after_extraction"] = self.open_supplies(5, 3)
        p.command("click", "SuppliesTutorKit")
        preview = p.command("layout_widgets", "SuppliesFeedback")["recovery"]["SuppliesFeedback"]
        kind = "法力" if p.profession == "Mage" else "生命"
        require(preview["fits"] and kind in preview["text"] and "元素球" in preview["text"],
                f"Wrong tutor supplies preview: {preview}")
        self.checks["tutor_preview"] = preview
        self.capture("tutor-preview")
        p.command("click", "SuppliesConfirm")
        require(self.bag() == saved, "Tutor potions bypassed the vault")
        p.command("click", "SuppliesTakeOne")
        bag = self.bag()
        additions = bag.keys() - saved.keys()
        require(len(additions) == 1 and all(bag.get(k) == v for k, v in saved.items()), "Changed crafted gear")
        potion = bag[next(iter(additions))]
        expected = "BackpackItem:" + ("ManaPotion" if p.profession == "Mage" else "HealthPotion")
        require(potion["definition"] == expected and potion["quantity"] == 1, f"Wrong tutor delivery: {bag}")
        self.checks["tutor_potion"] = potion
        p.command("click", "SuppliesBack")
        self.checks["after_tutor"] = self.balance(p, 2, 4, False, 3)
        p.command("click", "QuestBack")
        p.command("click", "SinglePlayerButton")
        p.ready("tutor_carry")
        p.wait("tutor orb carried", lambda s: s.get("orbs") == 4)
        self.checks["tutor_working_inventory"] = self.bag(working=True)
        require(self.checks["tutor_working_inventory"] == bag, "Incorrect carried potion count or stale gear")
        layout = p.command("economy_route")["recovery"]
        self.extract(self.room(layout, "Rest"))
        p.command("click", "CampQuests")
        self.balance(p, 2, 4, False, 3)
        p.command("click", "CampSuppliesButton")
        p.command("click", "SuppliesTakeAll")
        final = self.bag()
        require(final == {**bag, potion["instance"]: {**potion, "quantity": 2}}, "Return lost the stored potion")
        self.checks["restored_stack"] = final
        p.command("click", "SuppliesBack")
        p.command("click", "QuestBack")
        p.stop(through_camp=True)

    def verify(self):
        self.launch_solo("forge", fresh=True)
        self.earn_marks()
        before = self.purchase()
        ingredients = self.withdraw(before)
        saved = self.craft(before, ingredients)
        self.bring_to_next_run(saved)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.set_defaults(short=True)
    parser.add_argument("run")
    parser.add_argument("--profession", choices=tuple(PATTERNS), default="Mage")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--screenshots", action="store_true")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0:
        parser.error("Invalid run identifier or timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = ForgeSupplies(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("forge-supplies-validation.json")
    print(f"{len(runner.checks)} {args.profession} forge supply checks passed: {folder}")


if __name__ == "__main__":
    main()
