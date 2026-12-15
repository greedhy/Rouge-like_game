"""Exercise the camp courier and all three rescued residents through a fresh isolated Development player."""

import argparse
import re
from pathlib import Path

from verify_expedition_camp_restore import stamps
from verify_expedition_forge_supplies import ForgeSupplies
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


# Station, camp entry, exit, automatically selected supply, price and profession-independent hint.
RESIDENTS = (
    ("Chart", "CampCartographerButton", "ReturnFromChartButton", "支路勘测图", 3, "委托房"),
    ("Smith", "CampForge", "BackFromForge", "锻造样品", 2, "随身样品"),
    ("Tutor", "CampTutor", "BackFromTutor", "导师补给", 3, "元素球 3 枚"),
)


class CampServices(ForgeSupplies):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.courier_only = args.courier_only
        self.lobby_visit = args.lobby
        if args.compact:
            self.host.viewport_size = (1366, 768)
            self.host.layout_scale = 1.25
        self.report.update(mode="courier_only" if args.courier_only else "camp_services",
                           lobby_visit=args.lobby, viewport=self.host.viewport_size, scale=self.host.layout_scale,
                           fixture=("One isolated character. Send key events to the visible walk widget, use actual "
                                    "camp buttons and read visible Slate text. Full mode uses the economy fixture to "
                                    "position the player and clear rooms, then rescues each resident in a separate "
                                    "expedition. Compare saved files before and after previews without confirming."))

    def widgets(self, *names, visible=True):
        view = self.host.command("layout_widgets", ",".join(names))["recovery"]
        require((view["width"], view["height"]) == self.host.viewport_size
                and abs(view["scale"] - self.host.layout_scale) < .001, f"Unexpected viewport or UI scale: {view}")
        if visible:
            for name in names:
                require(view.get(name, {}).get("fits"), f"Missing or clipped {name}: {view}")
        return view

    def courier(self, lobby=False):
        p = self.host
        label = "信使犬 · 手册" if lobby else "信使犬 · 委托"
        target = "送来远征手册" if lobby else "查看委托"
        prefix = "lobby_courier" if lobby else "courier"
        p.command("click", "ExploreLobbyCamp" if lobby else "ExploreCamp")
        original = self.widgets("CourierStation", "CampWalkHint")
        require(original["CourierStation"]["text"] == label and "移动" in original["CampWalkHint"]["text"],
                f"Expected a visible sign and a walker outside interaction range: {original}")
        p.command("camp_keys", "left_down")
        try:
            # Poll the actual proximity hint rather than using a fixed frame count or teleporting to the station.
            for _ in range(12):
                near = self.widgets("CampWalkHint")
                if target in near["CampWalkHint"]["text"]:
                    break
            else:
                raise AssertionError(f"Walker did not reach the courier: {near}")
        finally:
            p.command("camp_keys", "left_up")
        arrival = self.widgets("CourierStation", "CampWalkHint")
        require(target in arrival["CampWalkHint"]["text"], f"Left the courier before interacting: {arrival}")
        self.capture(prefix)
        p.command("camp_keys", "interact")
        if lobby:
            page = self.widgets("ReturnFromGuideButton")
            require(not self.widgets("CampSuppliesButton", visible=False).get("CampSuppliesButton", {}).get("fits"),
                    "The lobby courier exposed the offline supply shop")
            p.command("click", "ReturnFromGuideButton")
        else:
            page = self.balance(p, 0, 0, False, 0)
            self.widgets("QuestBack", "CampSuppliesButton")
            p.command("click", "QuestBack")
        back = self.widgets("CourierStation", "CampWalkHint")
        require(back["CampWalkHint"]["text"] == arrival["CampWalkHint"]["text"],
                f"Returning from the courier lost the original station: {back}")
        p.command("camp_keys", "leave")
        require("CampWalkHint" not in self.widgets("CampWalkHint", visible=False), "Walk viewport stayed open")
        self.checks[prefix] = {"before": original, "arrived": arrival, "page": page, "returned": back}

    def check_locked(self):
        for name, entry, leave, *_ in RESIDENTS:
            self.host.command("click", entry)
            self.widgets(leave)
            keys = (name + "Readiness", name + "Offers")
            view = self.widgets(*keys, visible=False)
            require(all(key in view and not view[key]["fits"] for key in keys),
                    f"A missing resident already offered a service: {view}")
            self.host.command("click", leave)
            self.wait_camp()
        self.checks["no_offers_before_rescue"] = True

    def rescue_residents(self):
        # The first two successful runs give 3 + 2 marks. The third gives 2 plus the 3-mark milestone.
        self.earn_marks()
        self.clear_elite("tutor", 2)
        rest = self.room(self.floors[-1], "Rest")
        self.go(rest)
        for step in ("注水", "冻结", "符文导师交谈"):
            self.action(self.host, step)
            self.host.command("run_click", "ResidentQuest")
        self.host.wait("rune tutor rescue completed", lambda s: not s.get("resident_action"))
        self.extract(rest)
        self.host.command("click", "CampQuests")
        self.checks["earned"] = self.balance(self.host, 10, 3, False, 3)
        self.host.command("click", "QuestBack")

    def previews(self):
        p = self.host
        directory = self.folder / "User-host/Saved/SaveGames"
        before = stamps(directory)
        require("LoadSlot_0.json" in before, "Missing the isolated profile before opening resident offers")
        p.command("click", "ExploreCamp")
        state = p.wait("all three rescued residents and the courier in the world",
                       lambda s: s.get("sanctuary", {}).get("focused")
                       and sorted(s["sanctuary"]["residents"]) == ["Cartographer", "Courier", "RuneTutor", "Smith"])
        self.checks["all_residents"] = state["sanctuary"]
        self.capture("all-residents")
        self.checks["station_labels"] = self.widgets("CartographerStation", "SmithStation", "RuneTutorStation",
                                                     "CourierStation", "DepartureStation")
        p.command("camp_keys", "leave")
        self.wait_camp()
        for name, entry, leave, title, cost, hint in RESIDENTS:
            p.command("click", entry)
            info, shortcut = name + "Readiness", name + "Offers"
            view = self.widgets(info, shortcut, leave)
            message = view[info]["text"]
            require(all(text in message for text in (hint, title, f"需 {cost} 枚印记", "已有 10 枚")),
                    f"Incorrect {name} requirement or saved balance: {view}")
            self.capture(name.lower() + "-station")
            p.command("click", shortcut)
            detail = self.widgets("SuppliesFeedback", "SuppliesBack", "SuppliesConfirm")
            preview = detail["SuppliesFeedback"]["text"]
            require(all(text in preview for text in (title, f"{cost} 枚印记", f"兑换后剩余 {10 - cost} 枚印记")),
                    f"Shortcut selected the wrong offer: {preview}")
            if name == "Tutor":
                potion = "法力药水" if p.profession == "Mage" else "生命药水"
                require(potion in preview and "元素球" in preview, f"Wrong profession preview: {preview}")
            self.capture(name.lower() + "-preview")
            p.command("click", "SuppliesBack")
            returned = self.widgets(info, shortcut, leave)
            require(returned[info]["text"] == message, f"Preview changed the original service: {returned}")
            p.command("click", leave)
            self.wait_camp()
            require(stamps(directory) == before, f"{name} preview changed a save file")
            self.checks[name] = {"station": view, "preview": detail, "returned": returned}
        self.checks["preview_files_unchanged"] = len(before)

    def verify(self):
        p = self.host
        self.launch_solo("services", fresh=True)
        self.courier()
        self.wait_camp()
        if not self.courier_only:
            self.check_locked()
            self.rescue_residents()
            p.stop(through_camp=True)
            self.launch_solo("services_cold")
            self.previews()
        if self.lobby_visit:
            p.command("click", "MultiplayerButton")
            p.command("click", "CreateRoomButton")
            p.wait("listen host opens the lobby", lambda s: s.get("world") == "RoomLobby"
                   and s.get("is_owner") and not s.get("busy"))
            self.courier(lobby=True)
            p.command("click", "LeaveRoomButton")
            self.wait_camp()
        p.stop(through_camp=True)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", help="Unused isolated run ID")
    parser.add_argument("--game-exe", type=Path, help="Development game executable")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--profession", choices=("Mage", "Stander"), default="Mage")
    parser.add_argument("--compact", action="store_true", help="1366 x 768 at 125%% UI scale")
    parser.add_argument("--screenshots", action="store_true", help="Save courier, station and offer captures")
    parser.add_argument("--courier-only", action="store_true", help="Skip the three rescue runs and resident offers")
    parser.add_argument("--lobby", action="store_true", help="Also visit the guide through the listen host's courier")
    parser.set_defaults(short=True)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0:
        parser.error("Expected an unused isolated run ID and positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = CampServices(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("camp-services-validation.json")
    print(f"{len(runner.checks)} camp service checks passed in {folder}")


if __name__ == "__main__":
    main()
