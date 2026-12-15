"""Refuse a real rest save, retry twice and cold-reload the personal resource values and room allowance."""

import argparse
import math
import re
from pathlib import Path
from uuid import UUID

from verify_expedition_autosave import AutosaveRun
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


class RestAutosave(AutosaveRun):
    def setup_rest(self):
        """Use the existing merchant fixture to put both players at half health and mana before resting."""
        initial, route = self.open_chart()
        merchant, rest = (next(r for r in route["route"] if r["role"] == role) for role in ("Merchant", "Rest"))
        self.go(merchant)
        self.go(rest)
        self.rest = rest
        self.baseline = {}
        for probe in self.members:
            state = probe.wait("unused personal rest", lambda s: s.get("can_interact") and s.get("rested") is False)
            require(state["current_room"] == rest["id"], "Wrong service room")
            values = self.observe(probe)
            self.baseline[probe] = {k: values[k] for k in ("health", "mana")}
            require(all(v > 0 for v in self.baseline[probe].values()), "Expected two recoverable attributes")
        self.checks["half_resources"] = {p.profession: v for p, v in self.baseline.items()}
        return initial

    def assert_rest(self, point, used):
        """Compare the durable ledger, authoritative attributes and replicated personal HUD."""
        rows = {UUID(row["Character"]): row for row in point["RuntimeState"]["Data"]["Members"]}
        require(set(rows) == set(self.characters.values()), "Rest changed party membership")
        actual = {}
        for probe, character in self.characters.items():
            row = rows[character]
            rooms = [self.rest["id"]] if probe in used else []
            require(row["Economy"]["RestedRooms"] == rooms, f"{probe.role}: incorrect personal allowance")
            # Half the maximum plus 30% of maximum is 1.6 times the half-full fixture.
            expected = {k: v * (1.6 if rooms else 1.0) for k, v in self.baseline[probe].items()}
            for key, value in expected.items():
                require(math.isclose(row[key.title()], value, abs_tol=0.01),
                        f"{probe.role}: {key} saved as {row[key.title()]}, expected {value}")
            probe.wait("personal rest hint agrees with disk", lambda s: s.get("rested") == bool(rooms))
            self.sample(lambda s: all(math.isclose(s[k], v, abs_tol=0.01) for k, v in expected.items()),
                        probe, "Live resources do not match the committed rest")
            actual[probe.profession] = dict(expected, rooms=rooms)
        return actual

    def reject_duplicate(self, probe):
        old = self.journal.read_bytes()
        probe.command("interact_room")
        probe.wait("duplicate rest rejected by server", lambda s: "已使用此处的休整" in s.get("run_message", ""))
        require(self.journal.read_bytes() == old, "Failed duplicate rest committed another checkpoint")

    def verify(self):
        self.report["fixture"] = ("Route fixture positions the party via the merchant to obtain half resources. "
                                  "Use the real rest interaction, host retry button and a cold resume without camp save.")
        initial = self.setup_rest()
        actor = self.members[-1]
        point = self.refused_save("after_rest", lambda: actor.command("interact_room"), self.rest["id"])
        self.checks["after_retry"] = self.assert_rest(point, {actor})
        self.reject_duplicate(actor)
        for probe in reversed(self.members):
            probe.stop()
        resumed = self.launch(resume=True)
        for old, new in zip(initial, resumed):
            require(all(old[k] == new[k] for k in ("character", "expedition", "seed", "generation_digest"))
                    and old["world_run"] != new["world_run"] and new["current_room"] == self.rest["id"],
                    "A different player, layout or checkpoint was resumed")
        require(resumed[0]["checkpoint_revision"] == int(point["Revision"]), "Unexpected checkpoint on reload")
        self.go(self.rest)
        self.checks["after_reload"] = self.assert_rest(self.checkpoint(), {actor})
        self.reject_duplicate(actor)
        if not self.solo:
            self.host.command("interact_room")
            final = self.published(point, self.rest["id"])
            self.checks["host_still_eligible"] = self.assert_rest(final, set(self.members))
            self.reject_duplicate(self.host)
        for probe in reversed(self.members):
            probe.stop()
        self.report["passed"] = True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--solo", action="store_true")
    parser.set_defaults(guest_leave=False, discard=False)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run) or args.timeout <= 0:
        parser.error("Use a fresh isolated run name and a positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    trial = RestAutosave(folder, args)
    try:
        trial.verify()
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("rest-autosave.json")
    print(f"Rest autosave and cold reload passed in {folder}")
