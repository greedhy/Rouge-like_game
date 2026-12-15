"""Close one isolated game window or interrupt one real JSON replacement, then resume in a fresh process."""

import argparse
import ctypes
import hashlib
import json
import re
import time
from ctypes import wintypes
from pathlib import Path

from verify_expedition_recovery import require
from verify_expedition_rest_autosave import RestAutosave
from verify_expedition_resume import ROOT


def close_game_window(process):
    """Send WM_CLOSE only to the game window owned by this still-running, freshly launched child."""
    api = ctypes.WinDLL("user32", use_last_error=True)
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    api.EnumWindows.argtypes = (callback, wintypes.LPARAM)
    api.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    api.GetClassNameW.argtypes = (wintypes.HWND, wintypes.LPWSTR, ctypes.c_int)
    api.GetClientRect.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.RECT))
    api.PostMessageW.argtypes = (wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    windows = []

    def belongs_to_child(hwnd):
        owner = wintypes.DWORD()
        api.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        return owner.value == process.pid and process.poll() is None

    @callback
    def collect(hwnd, _):
        if belongs_to_child(hwnd):
            name = ctypes.create_unicode_buffer(128)
            rect = wintypes.RECT()
            if (api.GetClassNameW(hwnd, name, len(name)) and name.value == "UnrealWindow"
                    and api.GetClientRect(hwnd, ctypes.byref(rect)) and rect.right >= 640 and rect.bottom >= 360):
                windows.append(hwnd)
        return True

    require(api.EnumWindows(collect, 0) and len(windows) == 1, f"Expected a single game HWND, got {len(windows)}")
    require(belongs_to_child(windows[0]) and api.PostMessageW(windows[0], 0x0010, 0, 0),
            "Could not post WM_CLOSE to this trial's game window")
    require(process.wait(timeout=30) == 0, "Window close did not exit normally")


class InterruptedSave(RestAutosave):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.stage = args.stage
        self.host.checkpoint_interrupt = self.stage != "window"
        self.host.native_window = self.stage == "window"
        self.report.update(stage=self.stage, fixture=(
            "Fresh solo character. Trigger the personal rest action after the merchant half-resource fixture. "
            "Only this trial's child process may be closed. Check the committed primary before and after cold resume."
        ))

    def interrupt(self, original, pending, before):
        """The game thread holds its slot lock at the selected boundary, for at most 15 seconds."""
        probe = self.host
        marker = self.journal.parent.parent / "CheckpointPublish.ready"
        require(not marker.exists() and not pending.exists(), "Expected a clean isolated checkpoint directory")
        probe.command("arm_checkpoint", self.stage)
        probe.send("interact_room")
        expected = f"{self.stage} {self.journal.stem}"
        until = time.monotonic() + min(self.timeout, 20)
        while time.monotonic() < until:
            require(probe.process.poll() is None, "Game exited before the requested interruption")
            try:
                if marker.read_text(encoding="utf-8") == expected:
                    break
            except (FileNotFoundError, PermissionError):
                pass
            time.sleep(0.03)
        else:
            raise AssertionError(f"Did not reach {expected} while saving the rest")
        backup = self.journal.with_suffix(".json.bak")
        require(backup.read_bytes() == original, "Backup is not the exact prior primary at the publish boundary")
        require(pending.exists() == (self.stage == "before"), "Unexpected staging file at the barrier")
        candidate = (pending if self.stage == "before" else self.journal).read_bytes()
        point = json.loads(candidate.decode("utf-8-sig"))["Data"]["Floor"]
        require(int(point["Revision"]) == int(before["Revision"]) + 1 and point["SafeRoom"] == self.rest["id"]
                and point["RuntimeState"]["Data"]["Members"][0]["Economy"]["RestedRooms"] == [self.rest["id"]],
                "Barrier did not halt the expected rest commit")
        expected_primary = original if self.stage == "before" else candidate
        require(self.journal.read_bytes() == expected_primary and probe.process.poll() is None,
                "Primary changed before the interruption")
        # This is the Popen object owned by this test, never a PID supplied by another process.
        probe.process.terminate()
        require(probe.process.wait(timeout=30) == 1, "Expected the isolated Win32 child to be terminated")
        require(backup.read_bytes() == original and self.journal.read_bytes() == expected_primary,
                "Interruption changed the selected version")
        if self.stage == "before":
            require(pending.read_bytes() == candidate, "Lost the abandoned candidate before cold start")
        self.checks["candidate_sha256"] = hashlib.sha256(candidate).hexdigest()
        marker.unlink()
        return expected_primary

    def verify(self):
        initial, = self.setup_rest()
        original = self.journal.read_bytes()
        before = self.checkpoint()
        pending = self.journal.with_suffix(".json.pending")
        probe = self.host
        if self.stage == "window":
            pending.mkdir()
            try:
                probe.command("interact_room")
                self.checks["refused_notice"] = self.notice(probe, True, "房间操作后")
                close_game_window(probe.process)
            finally:
                pending.rmdir()
            expected = original
        else:
            expected = self.interrupt(original, pending, before)
        probe.report["processes"][probe.role]["exit_code"] = probe.process.returncode
        self.checks["original_sha256"] = hashlib.sha256(original).hexdigest()
        self.checks["primary_sha256"] = hashlib.sha256(expected).hexdigest()
        require(self.journal.read_bytes() == expected, "Closing the test game changed the selected primary")
        probe.checkpoint_interrupt = False
        probe.native_window = False
        restored, = self.launch(resume=True)
        post = self.stage == "after"
        destination = self.rest["id"] if post else before["SafeRoom"]
        require(all(initial[k] == restored[k] for k in ("expedition", "character", "seed", "generation_digest"))
                and initial["world_run"] != restored["world_run"] and restored["current_room"] == destination
                and restored["checkpoint_revision"] == int(before["Revision"]) + int(post)
                and self.journal.read_bytes() == expected, "Cold start selected the wrong checkpoint")
        self.checks["resumed"] = {"room": destination, "revision": restored["checkpoint_revision"]}
        if not post:
            # Revisit the same merchant and repeat the uncommitted action. Its new publish must clean the orphan.
            merchant = next(r for r in self.floors[0]["route"] if r["role"] == "Merchant")
            self.go(merchant)
            self.go(self.rest)
            require(not probe.read_state().get("rested"), "An unpublished rest consumed the allowance")
            probe.command("interact_room")
            self.published(before, self.rest["id"])
        else:
            self.go(self.rest)
        point = self.checkpoint()
        self.checks["final"] = self.assert_rest(point, {probe})
        self.reject_duplicate(probe)
        require(int(point["Revision"]) == int(before["Revision"]) + 1 and not pending.exists()
                and self.journal.with_suffix(".json.bak").read_bytes() == original,
                "Recovery left an orphan or published an extra revision")
        probe.stop()
        self.report["passed"] = True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--stage", required=True, choices=("before", "after", "window"))
    parser.add_argument("--game-exe", type=Path, required=True)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=100)
    parser.set_defaults(solo=True, discard=False, guest_leave=False)
    args = parser.parse_args()
    args.game_exe = args.game_exe.resolve(strict=True)
    if (not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run) or args.timeout <= 0
            or args.game_exe.name.lower() != "test_25d.exe" or args.game_exe.parent.name != "Win64"):
        parser.error("Use a fresh run, positive timeout and the project's native Win64 Development game")
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    trial = InterruptedSave(folder, args)
    try:
        trial.verify()
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("interrupt.json")
    print(f"Interruption {args.stage} and cold resume passed in {folder}")
