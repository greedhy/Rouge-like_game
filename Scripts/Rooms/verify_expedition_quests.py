"""Exercise personal room commissions, checkpoint resume, extraction and the camp shop in two LAN processes."""

import argparse
import re
import time
from pathlib import Path

from verify_expedition_onboarding import OnboardingRun
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


class QuestRun(OnboardingRun):
    def capture_camp_frame(self, probe, name):
        """UE on Windows can still hold the PNG exclusively after the command has been acknowledged."""
        source = self.folder / f"{probe.role}-ui.png"
        before = source.stat().st_mtime_ns if source.exists() else 0
        probe.command("screenshot")
        until = time.monotonic() + 20
        while time.monotonic() < until:
            try:
                data = source.read_bytes() if source.stat().st_mtime_ns > before else b""
            except (FileNotFoundError, PermissionError):
                data = b""
            if data.endswith(b"IEND\xaeB\x60\x82"):
                destination = self.folder / f"{name}.png"
                destination.write_bytes(data)
                self.report.setdefault("images", []).append(destination.name)
                return
            time.sleep(.1)
        raise TimeoutError(f"No complete UE frame for {name} from {source}")

    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.short = args.short
        self.report["fixture"] = (
            "Two fresh isolated characters. Use the economy fixture for positioning and lethal wave damage. "
            "Invoke the guest's normal room interaction for the chest, use actual oath, exit and shop buttons, "
            "then inspect personal replicated quest text and the visible camp balance after process restart."
        )
        self.report["mode"] = "single_extraction" if self.short else "three_extractions"
        for probe in self.members:
            probe.viewport_size = (1920, 1080)
            probe.layout_scale = 1.0

    def launch(self, suffix, fresh=False):
        self.pair(suffix, new_profiles=fresh, floor_travel=True, expedition_build=True, economy=True)
        profiles = {p.profession: p.wait("selected profile", lambda s: s.get("character"))["character"]
                    for p in self.members}
        require(len(set(profiles.values())) == 2, "The two LAN profiles must be distinct")
        require(profiles == self.checks.setdefault("characters", profiles), "A cold start selected another character")

    @staticmethod
    def progress(probe, roads, chest, elite, oath, marks):
        expected = (f"清剿道路 {roads}/2", f"遗物回收 {chest}/1", f"精英猎手 {elite}/1",
                    f"守关誓约 {oath}", f"撤离可得 {marks} 枚印记")
        state = probe.wait(f"{probe.profession}: {' / '.join(expected)}",
                           lambda s: all(part in s.get("quest_summary", "") for part in expected))
        return state["quest_summary"]

    def first_floor(self):
        start = self.open_expedition()
        layout = self.host.command("economy_route")["recovery"]
        self.floors.append(layout)
        for probe in self.members:
            self.progress(probe, 0, 0, 0, "未接取", 0)
        roads = [room for room in layout["route"] if room["role"] == "Combat" and not room["bounty"]]
        require(len(roads) >= 2, "The published route needs two distinct normal combat rooms")
        for count, room in enumerate(roads[:2], 1):
            self.clear_room(layout, room)
            self.checks[f"normal_clear_{count}"] = {
                p.profession: self.progress(p, count, 0, 0, "未接取", count - 1) for p in self.members
            }

        self.go(self.room(layout, "Treasure"))
        for probe in self.members:
            probe.wait("personal chest is available",
                       lambda s: s.get("can_interact") and s.get("chest_remaining", 0) > 0)
        self.guest.command("interact_room")
        self.guest.wait("guest received the complete personal chest", lambda s: s.get("chest_remaining") == 0)
        self.guest.command("interact_room")
        self.guest.wait("repeat chest request rejected", lambda s: "已领取" in s.get("run_message", ""))
        self.checks["chest_is_personal_and_not_repeatable"] = {
            "guest": self.progress(self.guest, 2, 1, 0, "未接取", 2),
            "host": self.progress(self.host, 2, 0, 0, "未接取", 1),
        }
        self.clear_room(layout, self.room(layout, "Elite"))
        rest = self.room(layout, "Rest")
        self.go(rest)
        for probe in self.members:
            probe.wait("the optional oath is available", lambda s: s.get("can_accept_quest") and s.get("orbs") == 1)
        self.guest.command("run_click", "AcceptGuardianQuest")
        self.checks["guest_signed_at_rest"] = self.progress(self.guest, 2, 1, 1, "已接取", 4)
        self.progress(self.host, 2, 0, 1, "未接取", 3)

        self.return_party()
        self.launch("resumed")
        for probe in self.members:
            probe.command("click", "CampQuests")
            self.checks[f"{probe.profession}_pending_not_credited"] = self.balance(probe, 0, 0, False, 0)
            for button in ("QuestOrb", "QuestPermit", "QuestBundle", "QuestConfirm"):
                self.require_disabled(probe, button)
            probe.command("click", "QuestBack")
        resumed = self.open_expedition(resume=True)
        require(all(start[key] == resumed[key] for key in ("expedition", "seed", "floor", "generation_digest"))
                and start["world_run"] != resumed["world_run"] and resumed["safe_room"] == rest["id"],
                "The cold restart did not restore the original rest checkpoint")
        self.checks["resumed_quest_state"] = {
            "expedition": resumed["expedition"], "seed": resumed["seed"], "room": rest["id"],
            "host": self.progress(self.host, 2, 0, 1, "未接取", 3),
            "guest": self.progress(self.guest, 2, 1, 1, "已接取", 4),
        }
        self.clear_room(layout, self.room(layout, "Boss"))
        self.host.command("gather_guardian_exit")
        self.checks["cleared_guardian"] = {
            "host": self.progress(self.host, 2, 0, 1, "未接取", 3),
            "guest": self.progress(self.guest, 2, 1, 1, "已完成", 6),
        }
        for probe in self.members:
            probe.wait("guardian exit enabled", lambda s: s.get("can_interact"))
            probe.command("run_click", "ExtractExpedition")
        self.wait_camp()

    @staticmethod
    def balance(probe, marks, orbs, unlocked, runs):
        """Read the selected profile through visible native widget text, never via a fixture profile grant."""
        view = probe.command("layout_widgets", "QuestBalance,QuestProgress")["recovery"]
        for name in ("QuestBalance", "QuestProgress"):
            require(view.get(name, {}).get("fits"), f"{probe.role}: missing or clipped {name}: {view}")
        expected = f"印记 {marks} · 元素球 {orbs} · 双份补给{'已解锁' if unlocked else '未解锁'}"
        require(view["QuestBalance"]["text"] == expected, f"{probe.role}: expected {expected}, saw {view}")
        require(f"营地常客 {runs}/3" in view["QuestProgress"]["text"], f"Incorrect milestone progress: {view}")
        return {name: view[name]["text"] for name in ("QuestBalance", "QuestProgress")}

    @staticmethod
    def require_disabled(probe, button):
        """The previous selection, if any, may not survive a rejected preview or a locked character."""
        probe.send("click", button)
        state = probe.wait(f"{button} is disabled", lambda s: s.get("last_id") == probe.command_id)
        require(state.get("command_error") == f"Button missing or disabled: {button}",
                f"The shop still accepts {button} without an available character or valid preview")

    def shop(self):
        for probe in self.members:
            probe.command("click", "CampQuests")
        self.checks["personal_settlement"] = {
            "host": self.balance(self.host, 3, 1, False, 1),
            "guest": self.balance(self.guest, 6, 1, False, 1),
        }
        self.guest.command("click", "QuestBundle")
        self.require_disabled(self.guest, "QuestConfirm")
        self.checks["bundle_requires_permit"] = self.balance(self.guest, 6, 1, False, 1)
        for probe, button, marks, orbs, unlocked in (
                (self.host, "QuestOrb", 1, 2, False),
                (self.guest, "QuestPermit", 3, 1, True),
                (self.guest, "QuestBundle", 0, 3, True)):
            probe.command("click", button)
            probe.command("click", "QuestConfirm")
            self.require_disabled(probe, "QuestConfirm")
            self.checks[button] = self.balance(probe, marks, orbs, unlocked, 1)
        for probe in self.members:
            probe.command("click", "QuestBack")
            probe.stop(through_camp=True)

    def read_camp(self, runs):
        # Only the third distinct expedition adds the once-only three-mark bonus.
        reward = 2 * (runs - 1) + (3 if runs == 3 else 0)
        records = {}
        for probe, marks, starting_orbs in ((self.host, 1, 2), (self.guest, 0, 3)):
            probe.command("click", "CampQuests")
            records[probe.profession] = self.balance(probe, marks + reward, starting_orbs + runs - 1,
                                                      probe is self.guest, runs)
            probe.command("click", "QuestBack")
        self.wait_camp()
        return records

    def verify(self):
        self.launch("fresh", fresh=True)
        self.first_floor()
        self.shop()
        self.launch("cold")
        self.checks["cold_shop_readback"] = self.read_camp(1)
        if not self.short:
            expeditions = {self.checks["resumed_quest_state"]["expedition"]}
            for runs in (2, 3):
                current = self.open_expedition()
                require(current["expedition"] not in expeditions, "The new expedition reused a settled ID")
                expeditions.add(current["expedition"])
                layout = self.host.command("economy_route")["recovery"]
                self.floors.append(layout)
                for probe, expected in ((self.host, runs), (self.guest, runs + 1)):
                    self.progress(probe, 0, 0, 0, "未接取", 0)
                    probe.wait("previous orb stock carried forward", lambda s: s.get("orbs") == expected)
                self.clear_room(layout, self.room(layout, "Elite"))
                for probe in self.members:
                    self.progress(probe, 0, 0, 1, "未接取", 2)
                self.extract(self.room(layout, "Rest"))
                self.checks[f"settlement_{runs}"] = self.read_camp(runs)
        for probe in self.members:
            probe.stop(through_camp=True)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--game-exe", type=Path, help="Development archive executable")
    parser.add_argument("--short", action="store_true", help="Stop after the first extraction and cold shop readback")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0:
        parser.error("Invalid run identifier or timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = QuestRun(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("quest-validation.json")
    print(f"{len(runner.checks)} LAN commission checks passed: {folder / 'quest-validation.json'}")


if __name__ == "__main__":
    main()
