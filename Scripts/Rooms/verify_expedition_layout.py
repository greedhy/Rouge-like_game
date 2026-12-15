"""Measure actual Slate geometry and native warnings at the two supported test resolutions."""

import argparse
import math
import re
from pathlib import Path

from verify_expedition_guardians import Guardians
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


class LayoutRun(Guardians):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.host.viewport_size = (1366, 768)
        self.guest.viewport_size = (1920, 1080)
        self.members = (self.host, self.guest)
        for probe in self.members:
            probe.layout_scale = 1.25
        self.report["fixture"] += (
            " Read live Slate geometry at 125% game DPI. Use the existing rest-room fixture for build previews, "
            "scroll the actual details panel, and capture the HUD marker during the authored boss warning."
        )

    @staticmethod
    def layout(probe, *names):
        report = probe.command("layout_widgets", ",".join(names))["recovery"]
        size = (report["width"], report["height"])
        require(size == probe.viewport_size and math.isclose(report["scale"], probe.layout_scale, abs_tol=0.001),
                f"{probe.role}: requested {probe.viewport_size} at {probe.layout_scale}, got {report}")
        return report

    @staticmethod
    def require_visible(report, *names):
        for name in names:
            require(report.get(name, {}).get("fits"), f"{name} is outside the drawable viewport or its scroll clip: {report}")

    def run_layout(self, probe, *names):
        combat_widgets = ("ManaBOx", "SpellGlobeBox")
        report = self.layout(probe, *names, "RunPanelFrame", *combat_widgets)
        self.require_visible(report, *names, "RunPanelFrame")
        panel = report["RunPanelFrame"]["pixels"]
        # The bottom combat overlay is a sibling viewport layer. Its bounds are
        # independent of the expedition panel's own clip.
        blockers = []
        for name in combat_widgets:
            require(name in report, f"Missing combat HUD bounds for {name}: {report}")
            left, top, right, bottom = report[name]["pixels"]
            if left < panel[2] and right > panel[0] and top < bottom:
                blockers.append(top)
        require(blockers and panel[3] + 1 <= min(blockers), f"Expedition panel overlaps combat HUD: {report}")
        return report

    def lobby(self):
        for probe in self.members:
            controls = ("CampObjective", "SinglePlayerButton", "ExpeditionRecordButton", "MultiplayerButton",
                        "CampQuests")
            view = self.layout(probe, *controls)
            self.require_visible(view, *controls)
            require("找回绘图师" in view["CampObjective"]["text"], "The first-run objective is blank")
            self.checks[probe.profession + "_camp_controls_fit"] = view
            probe.command("click", "CampQuests")
            probe.command("click", "QuestBundle")
            shop = ("QuestBalance", "QuestProgress", "QuestGuide", "QuestOrb", "QuestPermit", "QuestBundle",
                    "QuestFeedback", "QuestConfirm", "QuestBack", "CampSuppliesButton")
            view = self.layout(probe, *shop)
            self.require_visible(view, *shop)
            for name in ("清剿道路", "遗物回收", "精英猎手", "守关誓约"):
                require(name in view["QuestGuide"]["text"], f"The visible quest guide must include {name}")
            require("许可" in view["QuestFeedback"]["text"], "Locked bundle needs a visible explanation")
            self.checks[probe.profession + "_quest_shop_fit"] = view
            probe.command("click", "CampSuppliesButton")
            supply = ("SuppliesBalance", "SuppliesEquipped", "SuppliesUsage", "SuppliesBag", "SuppliesVault",
                      "SuppliesStoreOne", "SuppliesStoreAll", "SuppliesTakeOne", "SuppliesTakeAll",
                      "SuppliesForgeKit", "SuppliesClassPattern", "SuppliesBranchChart", "SuppliesTutorKit",
                      "SuppliesFeedback", "SuppliesConfirm", "SuppliesBack")
            view = self.layout(probe, *supply)
            self.require_visible(view, *supply)
            require("首次出发" in view["SuppliesBalance"]["text"], "Uninitialized backpack appeared empty")
            self.checks[probe.profession + "_supplies_fit"] = view
            probe.command("click", "SuppliesBack")
            probe.command("click", "QuestBack")
        super().lobby()

    def bottom_overlay(self, probe):
        combat = ("HealthBox", "ManaBOx", "SpellGlobeBox")
        menus = {"AttributeMenuButton": ("属性", 0), "Button_Backpack": ("背包", None), "SpellMenuButton": ("技能", 2)}
        buttons = tuple(f"{name}/Button" for name in menus)
        labels = tuple(f"{name}/Text_Button" for name in menus)
        view = self.layout(probe, *combat, *buttons, *labels, *menus, "WBP_HealthManaSpell_1")
        self.checks[probe.profession + "_bottom_overlay"] = view
        self.require_visible(view, *combat, *buttons, *labels)
        blockers = [view[name]["pixels"] for name in combat]
        opened_pages = {}
        for name, (label, page) in menus.items():
            text = view[f"{name}/Text_Button"]
            require(text["text"] == label, f"Unexpected label for {name}: {view}")
            x0, y0, x1, y1 = view[f"{name}/Button"]["pixels"]
            l0, t0, l1, t1 = text["pixels"]
            require(x0 <= l0 and y0 <= t0 and l1 <= x1 and t1 <= y1, f"{label} is clipped by its button: {view}")
            require(all(x1 <= a or x0 >= c or y1 <= b or y0 >= d for a, b, c, d in blockers),
                    f"{label} overlaps another functional HUD element: {view}")
            blockers.append((x0, y0, x1, y1))
            opened = probe.command("layout_open_overlay_menu", name)["recovery"]
            expected = {"page": page} if page is not None else {"backpack": True}
            require(opened == expected, f"The {label} button opened the wrong menu: {opened}")
            opened_pages[label] = opened
        view["opened_pages"] = opened_pages

    def encounter(self, number, class_name, down_name):
        if number == 1:
            rest = self.host.command("prepare_build_rest")["recovery"]["rest_room"]
            for probe in self.members:
                probe.wait("rest-room actions are ready", lambda s: s.get("current_room") == rest
                           and s.get("can_interact") and s.get("orbs"))
                self.checks[probe.profession + "_commission_fit"] = self.run_layout(
                    probe, "RunCommission", "AcceptGuardianQuest")
                self.bottom_overlay(probe)
                probe.command("run_click", "SecondProfessionBuild")
                probe.wait("the working build preview has opened", lambda s: s.get("build_preview"))
                probe.command("layout_scroll_end", "RunHint")
                # The next probe poll is after Slate has processed the requested scroll.
                fixed = ("RunStatus", "AskToLeaveExpedition", "ExtractExpedition", "PreviewExtraction")
                details = ("ConfirmProfessionBuild", "CancelProfessionBuild")
                view = self.run_layout(probe, *fixed, "ProfessionBuildPreview", *details)
                self.checks[probe.profession + "_rest_actions_fit_after_scrolling"] = view
                probe.command("run_click", "AskToLeaveExpedition")
                view = self.run_layout(probe, "LeaveExpeditionWarning", "ConfirmLeaveExpedition", "CancelLeaveExpedition")
                require(not probe.read_state().get("build_preview"), "Return confirmation kept the build preview open")
                self.checks[probe.profession + "_leave_confirmation_fits"] = view
                probe.command("run_click", "CancelLeaveExpedition")
        for probe in self.members:
            probe.command("layout_scroll_end", "RunHint")
            probe.command("layout_watch_warning")
        room = super().encounter(number, class_name, down_name)
        for probe in self.members:
            state = probe.wait(f"{probe.profession} caught the readable guardian warning",
                               lambda s: s.get("visible_guardian_warning", {}).get("fits"))
            warning = state["visible_guardian_warning"]
            require("首领" in warning["text"], f"Expected the native boss alert in the fixed HUD: {warning}")
            self.checks[f"{probe.profession}_floor_{number}_warning_fits"] = warning
            probe.command("run_click", "PreviewExtraction")
            probe.wait("the actual carry-out manifest is displayed", lambda s: "若现在撤离" in s.get("run_message", ""))
            probe.command("layout_scroll_end", "RunHint")
            controls = ("RunStatus", "PreviewExtraction", "ExtractExpedition", "ClaimRegionalTrophy")
            if number == 1:
                controls += ("DescendExpedition",)
            view = self.run_layout(probe, *controls)
            self.checks[f"{probe.profession}_floor_{number}_exit_controls_fit"] = view
        return room

    def verify(self):
        super().verify()
        self.report["warning_images"] = sorted(path.name for path in self.folder.glob("*-warning.png"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=70)
    parser.add_argument("--seed", type=int)
    parser.add_argument("--game-exe", type=Path)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = LayoutRun(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("viewport-layout-validation.json")
    print(f"{len(runner.checks)} live layout and guardian checks passed")


if __name__ == "__main__":
    main()
