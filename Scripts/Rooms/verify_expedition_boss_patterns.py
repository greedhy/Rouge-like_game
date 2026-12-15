"""Observe the deployed boss patterns in a fresh two-process, two-user expedition."""
import argparse
from pathlib import Path
import re
import time

from verify_expedition_guardians import Guardians, ROOT, require


class PatternTrial(Guardians):
    def capture(self, name):
        path = self.folder / f"{self.guest.role}-ui.png"
        stamp = path.stat().st_mtime_ns if path.exists() else 0
        self.guest.command("screenshot")
        until = time.monotonic() + 8
        while time.monotonic() < until:
            if path.exists() and path.stat().st_mtime_ns > stamp:
                image = path.read_bytes()
                if image.endswith(b"IEND\xaeB`\x82"):
                    (self.folder / (name + ".png")).write_bytes(image)
                    return
            time.sleep(.05)
        raise AssertionError(f"Missing guest viewport for {name}")

    def run_route(self):
        self.report["fixture"] = (
            "Real wave, two new characters. Pause AI after placement, refill guest health before each attack, "
            "exercise actual installed specs. Half-health roar uses the production selector."
        )
        self.pair("pattern", new_profiles=True, floor_travel=True, expedition_build=True)
        self.lobby()
        first, _ = self.depart()
        self.report["seed"] = first["seed"]
        setup = self.host.command("enter_guardian")["recovery"]
        for probe in (self.host, self.guest):
            probe.wait("entered boss room", lambda s: s.get("current_room") == setup["room"])
            probe.command("watch_guardian")
        self.guardian_state(self.host, "spawned actual wave", lambda v: v["wave_ready"])
        self.guest.wait("replicated stone guardian",
                        lambda s: "BP_StoneGolemElite_C" in s.get("guardian_probe", {}).get("class", ""))
        self.checks["stage"] = self.host.command("boss_pattern", "Stage")["recovery"]
        for name in ("PhaseRoar", "DelayedCircles", "Charge", "Barrage", "SpinningAxe", "Nova", "Pillars"):
            self.guardian_state(self.host, "previous GA recovered", lambda v: not v["attacking"])
            for _ in range(30):
                start = self.host.command("boss_pattern", name)["recovery"]
                if start["activated"]:
                    break
                time.sleep(.15)
            else:
                raise AssertionError(f"{name} never activated from the installed spec")
            views = [self.guardian_state(p, name + " visible mesh",
                                         lambda v: name in v["patterns"]) for p in (self.host, self.guest)]
            plans = [view["patterns"][name] for view in views]
            require(plans[0] and plans[0] == plans[1], f"{name} warning mismatch {plans}")
            observation = {"geometry": plans, "guest_before": start["before"]}
            self.checks[name] = observation
            if name in ("Barrage", "DelayedCircles", "Charge"):
                self.capture(name + "-warning")
            if name in ("Pillars", "Barrage", "SpinningAxe"):
                released = [self.guardian_state(p, name + " visible active meshes",
                                                lambda v: name in v["released"]) for p in (self.host, self.guest)]
                counts = [view["released"][name] for view in released]
                require(counts[0] == counts[1] and counts[0] > 0, f"Different active counts {counts}")
                observation["active"] = counts
                self.capture(name + "-active")
            if name == "Nova":
                for probe in (self.host, self.guest):
                    self.guardian_state(probe, "axe still moving while nova is telegraphed",
                                        lambda v: v["axe_during_nova"])
                observation["overlap"] = True
            if name in ("PhaseRoar", "DelayedCircles", "Nova"):
                self.guardian_state(self.host, "impact and recovery on server", lambda v: not v["attacking"])
                victim = self.guardian_state(self.guest, name + " real replicated health loss",
                                             lambda v: v["health"] < start["before"] and v["health"] > 0)
                observation["guest_after"] = victim["health"]
            print(f"{name} passed", flush=True)
        self.guardian_state(self.host, "last GA ended", lambda v: not v["attacking"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path, required=True)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=40)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,40}", args.run):
        parser.error("Use a fresh run ID")
    args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    trial = PatternTrial(folder, args)
    try:
        trial.verify()
    except Exception as exc:
        trial.report["error"] = str(exc)
        raise
    finally:
        trial.finish("boss-patterns.json")


if __name__ == "__main__":
    main()
