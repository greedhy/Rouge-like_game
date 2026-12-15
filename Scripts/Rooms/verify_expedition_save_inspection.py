"""Exercise the read-only slot inspector in isolated, independently restarted Win64 game processes."""

import argparse
import hashlib
import json
import re
import time
from pathlib import Path
from uuid import UUID

from verify_expedition_recovery import require
from verify_expedition_resume import ROOT, ResumeProbe, is_camp_menu


class InspectionProbe(ResumeProbe):
    ENTRY = "SaveInspectionButton"
    CLOSE = "CloseSaveInspection"
    PANEL = "SaveInspectionPanel"
    TEXT = "SaveInspectionReport"
    SLOTS = ("InspectSaveSlot0", "InspectSaveSlot1", "InspectSaveSlot2")
    CARDS = ("Switcher_0", "Switcher_1", "Switcher_2", "Button_Play", "Button_Delet", "Button_Quit")

    def start_menu(self, role, small=False):
        # Layout probes use a recovery UserDir even when only the local player enters the expedition.
        self.viewport_size = (1366, 768) if small else (1920, 1080)
        self.layout_scale = 1.25 if small else 1.0
        self.start(role, "host")
        view = self.layout([self.ENTRY, *self.CARDS], [self.PANEL])
        require((view["width"], view["height"]) == self.viewport_size
                and abs(view["scale"] - self.layout_scale) < 0.01, "Unexpected viewport or DPI")
        self.report["checks"][role] = {"selection": view}
        left, top, right, bottom = view[self.ENTRY]["pixels"]
        for control in self.CARDS:
            x, y, x_end, y_end = view[control]["pixels"]
            require(x_end <= left or right <= x or y_end <= top or bottom <= y,
                    f"Inspection button overlaps {control}")
        card_bottom = max(view[name]["pixels"][3] for name in self.CARDS[:3])
        footer_top = min(view[name]["pixels"][1] for name in self.CARDS[3:])
        require(footer_top >= card_bottom, f"Footer overlaps the character cards by {card_bottom - footer_top}px")
        if small:
            self.report["checks"][role]["entry_image"] = self.capture("selection-ui.png")

    def capture(self, copy_name=None):
        """UE overwrites a single capture per process, so wait for a fresh complete PNG before changing pages."""
        image = self.folder / f"{self.role}-ui.png"
        previous = image.stat().st_mtime_ns if image.exists() else 0
        self.command("screenshot")
        self.wait("inspection screenshot", lambda _: image.is_file() and image.stat().st_mtime_ns > previous
                  and image.read_bytes().endswith(b"IEND\xaeB`\x82"))
        if copy_name:
            (self.folder / copy_name).write_bytes(image.read_bytes())
        return copy_name or image.name

    def files(self):
        """Include timestamps to catch even a write of identical bytes. Never export credential contents."""
        return {path.relative_to(self.directory).as_posix(): (path.stat().st_mtime_ns,
                                                            hashlib.sha256(path.read_bytes()).hexdigest())
                for path in self.directory.rglob("*") if path.is_file()}

    def layout(self, visible, hidden):
        """Wait for Slate geometry after switching between the selection and inspection pages."""
        names = ",".join("LoadScreen/" + name for name in (*visible, *hidden, self.TEXT))
        until = time.monotonic() + min(self.timeout, 8)
        while time.monotonic() < until:
            state = self.command("layout_widgets", names)
            require(state["page"] == -1 and not state.get("character"), "Inspection selected a character")
            view = {k.removeprefix("LoadScreen/"): v for k, v in state["recovery"].items()}
            if (all(view.get(name, {}).get("fits") for name in visible)
                    and not any(view.get(name, {}).get("fits") for name in hidden)):
                return view
        raise AssertionError(f"{self.role}: expected visible {visible}, hidden {hidden}, got {view}")

    def report_text(self, slot, *expected):
        self.command("inspection_click", self.SLOTS[slot])
        view = self.layout([self.PANEL, self.CLOSE, *self.SLOTS], [self.ENTRY, *self.CARDS])
        # A long report can scroll. Its first line still has to begin inside the visible panel.
        report = view[self.TEXT]
        left, top, right, bottom = view[self.PANEL]["pixels"]
        x, y, x_end, y_end = report["pixels"]
        require(left <= x < x_end <= right + 1 and top <= y < min(bottom, y_end),
                f"Report did not start inside the panel: {view}")
        text = report["text"]
        require(all(term in text for term in ("只读", *expected)),
                f"{self.role}: unexpected report for slot {slot}: {text}")
        return text

    def inspect(self, before, *expected):
        checks = self.report["checks"][self.role]
        self.command("inspection_click", self.ENTRY)
        checks["panel"] = self.layout([self.PANEL, self.CLOSE, *self.SLOTS], [self.ENTRY, *self.CARDS])
        checks["slot0"] = self.report_text(0, *expected)
        checks["image"] = self.capture()
        for slot in (1, 2):
            empty = self.report_text(slot, "空槽")
            require("房主日志 · 进行中" not in empty and "角色主档 · 无法读取" not in empty,
                    "Previous slot leaked into the empty slot report")
            checks[f"slot{slot}"] = empty
        require(self.report_text(0, *expected) == checks["slot0"], "Switching slots changed the report")
        self.command("inspection_click", self.CLOSE)
        self.layout([self.ENTRY, *self.CARDS], [self.PANEL])
        require(self.files() == before, "Inspection changed the set of save files, timestamps or bytes")
        checks["unchanged_files"] = sorted(before)

    def verify(self):
        self.directory = self.folder / "User-host/Saved/SaveGames"
        self.report["fixture"] = ("One new local Mage and a real active solo expedition. The test only modifies "
                                  "its own newly created slot after the game exits. Compare all save file hashes "
                                  "and modification times before inspection, after closing the UI and after exit.")
        self.start_menu("empty")
        self.inspect({}, "空槽")
        self.command("create_character", "InspectQA", self.profession)
        self.wait("fresh Mage in camp", is_camp_menu)
        profile = self.directory / "LoadSlot_0.json"
        require(profile.resolve(strict=True).is_relative_to(self.folder.resolve()), "Unexpected save directory")
        initial = profile.read_bytes()
        self.command("click", "SinglePlayerButton")
        point = self.ready("active")
        self.command("run_click", "AskToLeaveExpedition")
        self.command("run_click", "ConfirmLeaveExpedition")
        self.wait("return to camp", is_camp_menu)
        self.stop(through_camp=True)

        # A new profile with no inventory changes may still have just one generation. In this case the
        # test supplies its own captured creation bytes for exercising the independent backup reader.
        backup = profile.with_suffix(".json.bak")
        if not backup.exists():
            with backup.open("xb") as stream:
                stream.write(initial)
            self.report["backup_source"] = "captured at character creation"
        else:
            self.report["backup_source"] = "game-generated"
        primary = profile.read_bytes()
        for data in (primary, backup.read_bytes()):
            require(UUID(json.loads(data)["Data"]["CharacterId"]) == UUID(point["character"]),
                    "The control and backup must belong to the same test character")
        before = self.files()
        self.start_menu("healthy", small=True)
        self.inspect(before, "角色主档 · 可读取", "上一份备份 · 可读取", "个人票据 · 房主",
                     "房主日志 · 进行中", "本机凭据 · 匹配", "最近安全点", "继续本次远征")
        self.stop()
        require(self.files() == before, "Closing after healthy inspection changed the saves")

        # Preserve the original outside SaveGames for diagnostics. Do not repair the intentionally damaged slot.
        (self.folder / "intact-test-profile.json").write_bytes(primary)
        profile.write_bytes(primary[:19])
        damaged = self.files()
        self.start_menu("truncated")
        self.inspect(damaged, "角色主档 · 无法读取", "上一份备份 · 可读取")
        self.stop()
        require(self.files() == damaged, "The unreadable character was rewritten or its backup was consumed")
        self.report["passed"] = True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run) or args.timeout <= 0:
        parser.error("Use a fresh isolated run name and a positive timeout")
    exe = args.game_exe.resolve(strict=True) if args.game_exe else None
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    probe = InspectionProbe(folder, args.run, exe, args.rhi, args.timeout, "Mage")
    try:
        probe.verify()
    except Exception as error:
        probe.report["error"] = str(error)
        raise
    finally:
        probe.finish(write_report=False)
        (folder / "inspection.json").write_text(json.dumps(probe.report, ensure_ascii=False, indent=2) + "\n",
                                                encoding="utf-8")
    print(f"Read-only save inspection passed in {folder}")
