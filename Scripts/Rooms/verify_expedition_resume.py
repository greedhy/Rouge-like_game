"""Create a real character, return to camp, and resume in a new Win64 process."""

import argparse
import json
import re
import subprocess
import time
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
EDITOR = Path("C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/Win64/UnrealEditor.exe")


def is_camp_menu(state, *, legacy=False):
    """Wait for the selected character's world, not LoadMenu's transient page during travel."""
    if state.get("page") != 0 or not state.get("character"):
        return False
    if legacy and state.get("world") == "LoadMenu":
        return True
    return (state.get("world") == "L_Sanctuary" and state.get("has_pawn")
            and not state.get("sanctuary", {}).get("walking"))


class ResumeProbe:
    def __init__(self, folder, run, game_exe, rhi, timeout, profession):
        self.folder = folder
        self.run = run
        self.game_exe = game_exe
        self.rhi = rhi
        self.timeout = timeout
        self.profession = profession
        self.role = ""
        self.process = None
        self.command_id = 0
        self.viewport_size = (1280, 900)
        self.layout_scale = None
        self.network_emulation = None
        self.checkpoint_interrupt = False
        self.native_window = False
        self.walk_in_camp = False
        self.report = {
            "run": run,
            "executable": str(game_exe or EDITOR),
            "rhi": rhi,
            "profession": profession,
            "processes": {},
            "checks": {},
            "passed": False,
        }

    def read_state(self):
        try:
            return json.loads((self.folder / f"{self.role}-state.json").read_text(encoding="utf-8-sig"))
        except (OSError, ValueError):
            # UE may still be writing the latest observation.
            return {}

    def wait(self, description, predicate, *, allow_run_failure=False):
        end = time.monotonic() + self.timeout
        while time.monotonic() < end:
            state = self.read_state()
            if self.process.poll() is not None:
                raise RuntimeError(f"{description}: game exited with code {self.process.returncode}")
            if not allow_run_failure and state.get("run_failure"):
                raise RuntimeError(f"{description}: {state['run_failure']}")
            if state and predicate(state):
                return state
            time.sleep(0.2)
        raise TimeoutError(f"{description}: {self.read_state()}")

    def send(self, operation, value="", field=""):
        self.command_id += 1
        path = self.folder / f"{self.role}-command.json"
        temp = path.with_suffix(".tmp")
        temp.write_text(json.dumps({"id": self.command_id, "op": operation, "value": value, "field": field}),
                        encoding="utf-8")
        # UE can briefly hold the old command open on Windows. Retry the same atomic rename and ID only.
        deadline = time.monotonic() + 2
        while True:
            try:
                temp.replace(path)
                break
            except PermissionError as error:
                if getattr(error, "winerror", None) not in (5, 32) or time.monotonic() >= deadline:
                    raise
                time.sleep(0.03)

    def command(self, operation, value="", field=""):
        self.send(operation, value, field)
        state = self.wait(f"{operation} {value}", lambda s: s.get("last_id") == self.command_id)
        if state.get("command_error"):
            raise RuntimeError(state["command_error"])
        return state

    def start(self, role, recovery_user=None, floor_travel=False, expedition_build=False, economy=False, *,
              performance=False):
        self.role = role
        self.command_id = 0
        prefix = [str(self.game_exe)] if self.game_exe else [str(EDITOR), str(ROOT / "test_25d.uproject"), "-game"]
        # Use the same fresh UserDir for both launches. Per-process roles keep their command streams independent.
        options = [
            "/Game/levels/LoadMenu", "-unattended", "-nosplash", "-windowed",
            f"-ResX={self.viewport_size[0]}", f"-ResY={self.viewport_size[1]}",
            "-RenderOffscreen", "-NoLiveCoding", "-DisablePlugins=SOMOLMCP",
            f"-{self.rhi}", "-SaveToUserDir", f"-UserDir={self.folder / ('User-' + (recovery_user or 'solo'))}",
            f"-abslog={self.folder / (role + '.log')}", "-RoomProbeColdStart",
            f"-RoomProbe={role}", f"-RoomProbeRun={self.run}",
        ]
        # Menu tests still enter the actual level. Walking tests use the user-facing default.
        if not self.walk_in_camp:
            options.append("-RoomProbeCampMenu")
        if performance:
            # UE 5.8's NavTasks emits numbered FName stats for runtime Recast meshes.
            # Disable that CSV category while retaining the frame, thread, GPU and RSS columns.
            options.extend(("-RoomProbePerformance", "-ForceRes", "-csvCompression=0",
                            "-ExecCmds=t.IdleWhenNotForeground 0,CsvCategory NavTasks disable"))
        else:
            options.extend(("-nosound", "-ExecCmds=t.MaxFPS 30"))
        if recovery_user:
            options.append("-RoomProbeRecovery")
        if floor_travel:
            options.append("-RoomProbeFloorTravel")
        if expedition_build:
            options.append("-RoomProbeExpeditionBuild")
        if economy:
            options.append("-RoomProbeEconomy")
        if self.checkpoint_interrupt:
            options.append("-RoomProbeCheckpointInterrupt")
        if self.native_window:
            # Only the isolated close-window test needs an actual HWND for its own game process.
            options.remove("-RenderOffscreen")
        if self.network_emulation is not None:
            lag_ms, loss_percent = self.network_emulation
            options.extend(("-RoomProbeNetwork", f"-PktLag={lag_ms}", f"-PktLoss={loss_percent}"))
        if self.layout_scale is not None:
            options.extend(("-ForceRes", f"-RoomProbeUIScale={self.layout_scale}"))
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        self.process = subprocess.Popen(prefix + options, cwd=self.folder, startupinfo=startup)
        self.report["processes"][role] = {"pid": self.process.pid}
        self.wait(f"{role}: real save screen", lambda s: s.get("world") == "LoadMenu")

    def stop(self, through_camp=False):
        if self.process and self.process.poll() is None:
            if through_camp:
                self.command("click", "CampExitButton")
                self.command("click", "QuitGameButton")
                self.send("click", "ConfirmCampExitButton")
            else:
                self.send("quit")
            self.process.wait(timeout=30)
        if not self.process or self.process.returncode != 0:
            raise RuntimeError(f"{self.role}: normal exit failed")
        self.report["processes"][self.role]["exit_code"] = self.process.returncode

    def ready(self, check):
        state = self.wait(check, lambda s: s.get("world") == "L_RoguelikeRun"
                          and s.get("net_mode") == 0 and s.get("generation_participants") == 1
                          and s.get("generation_ready") and s.get("run_exploring")
                          and s.get("safe_room") not in (None, "", "None") and s.get("checkpoint_revision", 0) > 0
                          and s.get("current_room") == s.get("safe_room")
                          and s.get("expedition") and s.get("character") and s.get("world_run")
                          and s.get("generation_digest")
                          and s.get("local_stander") == (self.profession == "Stander"))
        self.report["checks"][check] = {
            name: state[name] for name in ("character", "expedition", "world_run", "generation_digest",
                                           "seed", "floor", "safe_room", "current_room", "checkpoint_revision")
        }
        return self.report["checks"][check]

    def verify(self):
        self.start("first")
        self.command("create_character", "ResumeQA", self.profession)
        self.wait("new character opens camp", is_camp_menu)
        self.command("click", "SinglePlayerButton")
        first = self.ready("initial_safe_point")
        self.command("run_click", "AskToLeaveExpedition")
        self.command("run_click", "ConfirmLeaveExpedition")
        self.wait("return to camp", is_camp_menu)
        self.report["checks"]["return_to_camp"] = True
        self.stop(through_camp=True)
        self.report["checks"]["quit_from_camp"] = True

        self.start("restarted")
        self.command("open_character")
        self.wait("stored character opens camp", lambda s: is_camp_menu(s) and s.get("character") == first["character"])
        self.command("click", "ExpeditionRecordButton")
        self.command("click", "ResumeExpedition")
        resumed = self.ready("restored_safe_point")
        for key in ("character", "expedition", "generation_digest", "seed", "floor", "safe_room"):
            if resumed[key] != first[key]:
                raise AssertionError(f"Resume changed {key}: {first[key]} -> {resumed[key]}")
        if resumed["world_run"] == first["world_run"] or resumed["checkpoint_revision"] < first["checkpoint_revision"]:
            raise AssertionError("Resume must give the reloaded world a new run ID and keep the committed revision")
        self.report["checks"]["same_checkpoint_after_restart"] = True
        self.stop()
        self.report["passed"] = True

    def finish(self, *, write_report=True):
        if self.process and self.process.poll() is None:
            # A failed test only terminates the process it launched and retains its isolated saves.
            self.process.terminate()
            self.process.wait(timeout=30)
        if write_report:
            (self.folder / "resume-validation.json").write_text(
                json.dumps(self.report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path, help="Native Development game executable inside the packaged archive")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--profession", choices=("Mage", "Stander"), default="Mage")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run):
        parser.error("Invalid run identifier")
    game_exe = args.game_exe.resolve(strict=True) if args.game_exe else None
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    probe = ResumeProbe(folder, args.run, game_exe, args.rhi, args.timeout, args.profession)
    try:
        probe.verify()
    except Exception as error:
        probe.report["error"] = str(error)
        raise
    finally:
        probe.finish()
    print(f"{len(probe.report['checks'])} cold resume checks passed: {folder / 'resume-validation.json'}")


if __name__ == "__main__":
    main()
