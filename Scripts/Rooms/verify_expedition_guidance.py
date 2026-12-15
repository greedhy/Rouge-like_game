"""Verify player-visible save guidance against real LAN journals. Only use isolated test directories."""

import argparse
import hashlib
import json
import re
from pathlib import Path
from uuid import UUID

from verify_expedition_recovery import ExpeditionRecovery, require
from verify_expedition_resume import ROOT, is_camp_menu


def text_box(probe, name, *expected):
    view = probe.command("layout_widgets", name)["recovery"].get(name, {})
    text = view.get("text", "")
    require(view.get("fits") and all(term in text for term in expected),
            f"{probe.role}: expected visible {name} with {expected}, got {text!r}")
    return text


class Guidance(ExpeditionRecovery):
    def verify(self):
        self.host.layout_scale = self.guest.layout_scale = 1.25
        self.host.viewport_size, self.guest.viewport_size = (1366, 768), (1920, 1080)
        self.pair("guide", new_profiles=True, floor_travel=True, expedition_build=True, economy=True)
        self.host.command("economy_chart", "1551627514")
        self.lobby()
        first, _ = self.depart(chart=True)
        directory = self.folder / "User-host/Saved/SaveGames"
        journal = directory / f"ExpeditionRun_{UUID(first['expedition']).hex.upper()}.json"
        original = hashlib.sha256(journal.read_bytes()).digest()
        point = json.loads(journal.read_text(encoding="utf-8"))["Data"]["Floor"]
        room = point["SafeRoom"]
        for probe in (self.host, self.guest):
            self.checks[probe.role + "_status"] = text_box(probe, "RunStatus", "已保存", "遗迹工坊", room)

        # Fail the real save immediately before the host would notify the guest. The old journal must survive.
        self.host.command("run_click", "AskToLeaveExpedition")
        self.checks["exploring"] = text_box(self.host, "LeaveExpeditionWarning", "房主", room, "保存")
        pending = journal.with_suffix(".json.pending")
        pending.mkdir()
        try:
            self.host.command("run_click", "ConfirmLeaveExpedition")
            self.checks["failed_save"] = text_box(self.host, "LeaveExpeditionWarning", "保存失败", "重试", room)
            require(hashlib.sha256(journal.read_bytes()).digest() == original, "Refused save advanced the journal")
            require(self.guest.read_state().get("world") == "L_RoguelikeRun", "Guest was told to leave before commit")
        finally:
            pending.rmdir()
        self.host.command("run_click", "ConfirmLeaveExpedition")
        for probe in (self.host, self.guest):
            probe.wait("retry returns the party", is_camp_menu)
            probe.stop()
        latest = json.loads(journal.read_text(encoding="utf-8"))["Data"]["Floor"]
        require(int(latest["Revision"]) == int(point["Revision"]) + 1 and latest["SafeRoom"] == room,
                "Save retry did not create exactly one new revision in the same safe room")

        self.pair("return", floor_travel=True, expedition_build=True, economy=True)
        for probe, label in ((self.host, "召回队友"), (self.guest, "联系房主")):
            probe.command("click", "ReturnToSaveButton")
            probe.wait("returned to the save selection world",
                       lambda s: s.get("world") == "LoadMenu" and not s.get("widget"))
            controls = ["LoadScreen/" + name for name in ("Switcher_0", "Switcher_1", "Switcher_2",
                                                         "Button_Play", "Button_Delet", "Button_Quit")]
            cards = probe.command("layout_widgets", ",".join(controls))["recovery"]
            require(all(cards.get(name, {}).get("fits") for name in controls),
                    f"Selection controls are clipped: {cards}")
            self.checks[probe.role + "_cards"] = cards
            self.checks[probe.role + "_slot"] = text_box(probe, "LoadSlot0Status", label)
            probe.command("open_character")
            probe.wait("back to camp for the same character", is_camp_menu)
        self.checks["host_camp"] = text_box(self.host, "CampObjective", "原队友", "远征记录", room)
        self.checks["guest_camp"] = text_box(self.guest, "CampObjective", "原房主", "远征记录")
        self.lobby()
        self.guest.command("click", "ReadyRoomButton")
        self.host.wait("ready for the original expedition", lambda s: s.get("start_button_enabled"))
        self.host.command("click", "StartRoomButton")
        self.checks["priority"] = text_box(self.host, "ExpeditionRecordSummary", "安全点", room)
        self.host.command("click", "ResumeExpedition")
        host = self.ready(self.host, 2, 2)
        guest = self.ready(self.guest, 3, 2)
        require(host["expedition"] == guest["expedition"] == first["expedition"], "A fresh expedition was started")

        route = self.host.command("economy_route")["recovery"]["route"]
        target = next(cell["id"] for cell in route if cell["role"] == "Combat")
        require(target != room, "This test needs a distinct combat room")
        self.guest.command("run_click", "AskToLeaveExpedition")
        self.checks["guest_before_combat"] = text_box(self.guest, "LeaveExpeditionWarning", "暂离", room)
        self.host.command("economy_move", target)
        self.host.wait("in combat away from the checkpoint",
                       lambda s: s.get("current_room") == target and not s.get("run_exploring"))
        self.host.command("run_click", "AskToLeaveExpedition")
        for probe in (self.host, self.guest):
            self.checks[probe.role + "_combat"] = text_box(
                probe, "LeaveExpeditionWarning", "战斗", "重来", "战利品", room,
                "房主" if probe is self.host else "暂离")
            require(target not in self.checks[probe.role + "_combat"], "Current room was mislabeled as committed")
        self.guest.command("run_click", "CancelLeaveExpedition")
        self.host.command("run_click", "ConfirmLeaveExpedition")
        for probe in (self.host, self.guest):
            probe.wait("camp after combat return", is_camp_menu)
            probe.stop()
        self.report["passed"] = True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=100)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run):
        parser.error("Use a fresh isolated run name")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    trial = Guidance(folder, args)
    try:
        trial.verify()
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("guidance.json")
    print("LAN checkpoint, failed-save retry and entry guidance passed")
