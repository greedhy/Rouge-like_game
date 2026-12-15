"""Verify an optional branch, personal contracts, cold resume and settlement in two isolated LAN games."""

import argparse
import re
from pathlib import Path

from verify_expedition_quests import QuestRun
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


CONTRACTS = {
    "LostManifest": ("遗失的货单", "Treasure", 1, 2),
    "GuardChallenge": ("护卫的挑战", "Elite", 1, 2),
    "BrokenPassage": ("失守的通道", "Combat", 2, 3),
}


class BranchEvents(QuestRun):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.seed = args.seed
        self.check_travel = args.travel
        self.require_passage = args.require_passage or args.travel
        self.screenshots = args.screenshots
        self.report.update(mode="event_branch", seed=self.seed, travel=self.check_travel, fixture=(
            "Use the host's isolated chart, reposition the party and accelerate actual encounters through the "
            "economy fixture. Accept contracts through real HUD buttons, use normal chest interaction, cold "
            "resume from the event room, vote to extract and read the two personal shop balances."
        ))

    def load_route(self):
        """Inspect frozen targets independently of the current member's UI and the mutable room phase."""
        layout = self.host.command("economy_route")["recovery"]
        self.floors.append(layout)
        require(layout["seed"] == self.seed, "The chart did not use the expected seed")
        require(layout == self.floors[0], "Event room, placement or frozen offer order changed on the same chart")
        self.rooms = {room["id"]: room for room in layout["route"] + layout["event_rooms"]}
        events = [room for room in layout["event_rooms"] if room["role"] == "Event"]
        require(len(events) == 1 and not events[0]["bounty"], f"No independent branch on seed {self.seed}")
        self.event = events[0]
        self.offers = {}
        for index, row in enumerate(layout["event_offers"]):
            key = row["id"]
            require(key in CONTRACTS and key not in self.offers, f"Unknown or duplicate offer: {row}")
            _, role, count, marks = CONTRACTS[key]
            require(row["version"] == 1 and row["marks"] == marks, f"Unexpected reward: {row}")
            require(len(row["targets"]) == len(set(row["targets"])) == count, f"Invalid targets: {row}")
            for target in row["targets"]:
                room = self.rooms.get(target)
                require(room and room["role"] == role and not room["bounty"], f"Wrong target: {row} / {room}")
            self.offers[key] = {**row, "index": index}
        required = {"LostManifest", "GuardChallenge"}
        if self.require_passage:
            required.add("BrokenPassage")
        require(required <= self.offers.keys(), f"Seed {self.seed} lacks {required - self.offers.keys()}")
        return layout

    def visit_event(self, probe, unavailable=()):
        """Check that disabling one objective preserves all other offer indices on this client."""
        def matches(state):
            labels = state.get("event_offers", [])
            return (state.get("current_room") == self.event["id"] == state.get("event_room")
                    and state.get("can_interact") and len(labels) >= len(self.offers)
                    and all((not labels[offer["index"]] if key in unavailable
                             else CONTRACTS[key][0] in labels[offer["index"]])
                            for key, offer in self.offers.items()))

        view = probe.wait("personal event availability", matches)
        buttons = [f"AcceptRoomEvent{offer['index']}" for key, offer in self.offers.items() if key not in unavailable]
        visible = probe.command("layout_widgets", ",".join([*buttons, "RunEventHint"]))["recovery"]
        for button in buttons:
            require(visible.get(button, {}).get("fits"), f"Event button unavailable or clipped: {visible}")
        if "LostManifest" in unavailable:
            reason = "遗失的货单已撤下 · 本人已领完宝箱"
            hint = visible.get("RunEventHint", {})
            require(reason in view["event_hint"] and reason in hint.get("text", "") and hint.get("fits"),
                    f"Missing explanation for the withdrawn chest task: {hint}")
        return {"offers": view["event_offers"], "buttons": visible}

    def navigation(self, probe, key):
        """After cold resume the personal text, target and next door must all refer to the chosen contract."""
        progress = self.track(probe, key)
        view = probe.command("layout_widgets", "RunEventHint,RunHint")["recovery"]
        hint = view.get("RunEventHint", {})
        require(hint.get("fits") and hint.get("text", "").startswith(progress["hint"])
                and re.search("[东西南北]门", hint["text"]), f"Missing active contract or direction: {view}")
        require("〔委托方向〕" in view.get("RunHint", {}).get("text", ""), f"Missing door marker: {view}")
        if self.screenshots:
            probe.command("screenshot")
        return {**progress, "hud": view}

    def expect_unavailable(self, probe, key):
        button = f"AcceptRoomEvent{self.offers[key]['index']}"
        probe.send("run_click", button)
        view = probe.wait("unavailable event action", lambda s: s.get("last_id") == probe.command_id)
        require(view.get("command_error") == f"Run button missing, hidden or disabled: {button}",
                f"{probe.role} can still select {key}")

    def target(self, key, step=0):
        return self.rooms[self.offers[key]["targets"][step]]

    def track(self, probe, key, step=0):
        targets = self.offers[key]["targets"]
        target = targets[step] if step < len(targets) else "None"
        title = CONTRACTS[key][0]
        state = probe.wait(f"{title} target {target}",
                           lambda s: s.get("event_target") == target and title in s.get("event_hint", "")
                           and ("已完成" in s["event_hint"]) == (step == len(targets))
                           and not any(s.get("event_offers", [])))
        return {"room": state["current_room"], "target": state["event_target"], "hint": state["event_hint"]}

    def accept(self, probe, key):
        probe.command("run_click", f"AcceptRoomEvent{self.offers[key]['index']}")
        selected = self.track(probe, key)
        self.expect_unavailable(probe, key)
        return selected

    def collect(self, probe):
        self.go(self.target("LostManifest"))
        probe.wait("personal chest", lambda s: s.get("can_interact") and s.get("chest_remaining", 0) > 0)
        probe.command("interact_room")
        probe.wait("last personal item received", lambda s: s.get("chest_remaining") == 0)
        probe.command("interact_room")
        probe.wait("already claimed", lambda s: "已领取" in s.get("run_message", ""))

    def balances(self, label, host, guest, orbs, runs):
        records = {}
        for player, expected in ((self.host, host), (self.guest, guest)):
            player.command("click", "CampQuests")
            records[player.profession] = self.balance(player, expected, orbs, False, runs)
            player.command("click", "QuestBack")
        self.checks[label] = records

    def first_contracts(self):
        self.launch("event", fresh=True)
        self.host.command("economy_chart", str(self.seed))
        self.lobby()
        initial = self.depart(chart=True)
        layout = self.load_route()
        self.go(self.event)
        self.checks["initial_offers"] = {p.profession: self.visit_event(p) for p in self.members}
        if self.screenshots:
            self.host.command("screenshot")
        self.checks["guest_took_manifest"] = self.accept(self.guest, "LostManifest")
        self.checks["host_retains_choices"] = self.visit_event(self.host)
        self.checks["host_took_guard"] = self.accept(self.host, "GuardChallenge")
        self.return_party()
        self.launch("event_resume")
        self.balances("pending_not_paid", 0, 0, 0, 0)
        self.lobby()
        resumed = self.depart(resume=True)
        for before, after in zip(initial, resumed):
            require(all(before[k] == after[k] for k in ("character", "expedition", "seed", "floor", "generation_digest"))
                    and before["world_run"] != after["world_run"] and after["current_room"] == self.event["id"],
                    "The original event checkpoint was not restored to the selected character")
        require(resumed[0]["safe_room"] == self.event["id"], "Event acceptance failed to save at its service room")
        self.load_route()
        self.checks["cold_resume"] = {
            "expedition": resumed[0]["expedition"], "digest": resumed[0]["generation_digest"],
            "host": self.navigation(self.host, "GuardChallenge"), "guest": self.navigation(self.guest, "LostManifest"),
        }
        self.collect(self.guest)
        self.checks["guest_chest_only"] = {
            "guest": self.track(self.guest, "LostManifest", 1), "host": self.track(self.host, "GuardChallenge"),
            "guest_summary": self.progress(self.guest, 0, 1, 0, "未接取", 3),
            "host_summary": self.progress(self.host, 0, 0, 0, "未接取", 0),
        }
        self.clear_room(layout, self.target("GuardChallenge"))
        self.checks["elite_does_not_replace_guest_event"] = {
            "host": self.track(self.host, "GuardChallenge", 1), "guest": self.track(self.guest, "LostManifest", 1),
            "host_summary": self.progress(self.host, 0, 0, 1, "未接取", 4),
            "guest_summary": self.progress(self.guest, 0, 1, 1, "未接取", 5),
        }
        self.extract(self.room(layout, "Rest"))
        self.balances("first_personal_settlement", 4, 5, 1, 1)

    def second_contracts(self):
        """The same chart may be replayed. Only the player who emptied their own chest loses that option."""
        self.lobby()
        current = self.depart(chart=True)[0]
        require(current["expedition"] != self.checks["cold_resume"]["expedition"], "Settled ID reused")
        layout = self.load_route()
        self.collect(self.guest)
        self.go(self.event)
        self.checks["guest_cannot_sign_after_chest"] = self.visit_event(self.guest, {"LostManifest"})
        self.expect_unavailable(self.guest, "LostManifest")
        self.checks["host_can_still_sign"] = self.visit_event(self.host)
        self.accept(self.host, "LostManifest")
        passage = "BrokenPassage" in self.offers
        if passage:
            self.checks["passage_start"] = self.accept(self.guest, "BrokenPassage")
        self.collect(self.host)
        self.track(self.host, "LostManifest", 1)
        self.progress(self.guest, 0, 1, 0, "未接取", 1)
        if passage:
            for step in range(2):
                self.clear_room(layout, self.target("BrokenPassage", step))
                self.checks[f"passage_after_{step + 1}"] = self.track(self.guest, "BrokenPassage", step + 1)
                self.progress(self.guest, step + 1, 1, 0, "未接取", 1 if step == 0 else 5)
        self.progress(self.host, 2 if passage else 0, 1, 0, "未接取", 4 if passage else 3)
        self.extract(self.room(layout, "Rest"))
        self.balances("second_personal_settlement", 8 if passage else 7, 10 if passage else 6, 1, 2)

    def depth_contracts(self, label):
        """The previous floor's finished and expired contracts both consume this run's event slot."""
        records = {}
        for probe, title, status in ((self.host, "遗失的货单", "已完成"), (self.guest, "失守的通道", "已错过")):
            state = probe.wait(f"{probe.role} retained {title} / {status} after descent",
                               lambda s: s.get("floor") == 2 and title in s.get("event_hint", "")
                               and status in s["event_hint"] and s.get("event_room") == "None"
                               and s.get("event_target") == "None" and not any(s.get("event_offers", [])))
            for key in self.offers:
                self.expect_unavailable(probe, key)
            records[probe.profession] = {
                "room": state["current_room"], "event": state["event_hint"],
                "summary": self.progress(probe, 0, int(probe is self.host), 0, "未接取", 3 if probe is self.host else 0),
            }
        self.checks[label] = records

    def travel_contracts(self):
        """A third extraction qualifies only the host for the one-off career bonus."""
        self.lobby()
        start = self.depart(chart=True)[0]
        layout = self.load_route()
        self.go(self.event)
        for probe in self.members:
            self.visit_event(probe)
        self.accept(self.host, "LostManifest")
        self.accept(self.guest, "BrokenPassage")
        self.collect(self.host)
        self.checks["before_descent"] = {
            "expedition": start["expedition"], "host": self.track(self.host, "LostManifest", 1),
            "guest": self.track(self.guest, "BrokenPassage"),
        }
        boss = self.room(layout, "Boss")
        self.clear_room(layout, boss)
        self.host.command("gather_guardian_exit")
        for probe in self.members:
            probe.wait("guardian exit ready", lambda s: s.get("current_room") == boss["id"] and s.get("can_interact"))
            probe.command("run_click", "DescendExpedition")
        arrival = [
            p.wait("party descended together", lambda s: s.get("expedition") == start["expedition"]
                   and s.get("floor") == 2 and s.get("generation_ready") and s.get("generation_participants") == 2
                   and s.get("run_exploring") and s.get("generation_digest") and s.get("world_run") != start["world_run"]
                   and s.get("current_room") == start["safe_room"])
            for p in self.members
        ]
        require(arrival[0]["generation_digest"] == arrival[1]["generation_digest"], "Different second-floor layouts")
        depths = self.host.command("economy_route")["recovery"]
        self.floors.append(depths)
        self.depth_contracts("depths_entry")
        self.return_party()
        self.launch("depths_resume")
        self.balances("depths_pending_not_paid", 8, 10, 1, 2)
        self.lobby()
        resumed = self.depart(resume=True)
        for before, after in zip(arrival, resumed):
            require(all(before[k] == after[k] for k in ("character", "expedition", "seed", "floor", "generation_digest"))
                    and before["world_run"] != after["world_run"] and before["current_room"] == after["current_room"],
                    "Cold resume returned to a different expedition, member or floor")
        require(self.host.command("economy_route")["recovery"] == depths, "Second-floor event plan changed on reload")
        self.depth_contracts("depths_cold_resume")
        for room in depths["event_rooms"]:
            if room["role"] == "Event":
                self.go(room)
                for probe in self.members:
                    probe.wait("in range of the second event board", lambda s: s.get("can_interact"))
                self.depth_contracts("depths_board_cannot_sign_again")
        self.extract(self.room(depths, "Rest"))
        # Host 8 + chest 1 + event 2 + career bonus 3. Guest earned nothing, so stays at 2/3.
        records = {}
        for player, marks, runs in ((self.host, 14, 3), (self.guest, 10, 2)):
            player.command("click", "CampQuests")
            records[player.profession] = self.balance(player, marks, 1, False, runs)
            player.command("click", "QuestBack")
        self.checks["depths_extraction"] = records

    def verify(self):
        self.first_contracts()
        if not self.short:
            self.second_contracts()
        if self.check_travel:
            self.travel_contracts()
        for probe in self.members:
            probe.stop(through_camp=True)
        if self.screenshots:
            images = ["host_event-ui.png", "host_event_resume-ui.png", "guest_event_resume-ui.png"]
            require(all((self.folder / name).is_file() for name in images), "At least one HUD image is missing")
            self.report["images"] = images
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--seed", type=int, default=2)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--screenshots", action="store_true", help="Capture the board and both restored HUDs")
    parser.add_argument("--travel", action="store_true", help="Add a third run with descent, cold resume and extraction")
    parser.add_argument("--game-exe", type=Path, help="Development archive executable")
    options = parser.add_mutually_exclusive_group()
    options.add_argument("--short", action="store_true", help="Stop after the first extraction")
    options.add_argument("--require-passage", action="store_true", help="Require and test all three contracts")
    args = parser.parse_args()
    if args.travel and args.short:
        parser.error("--travel requires both initial expeditions; remove --short")
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0 or not 0 <= args.seed < 2**31:
        parser.error("Invalid run identifier, timeout or chart seed")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = BranchEvents(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("quest-events-validation.json")
    print(f"{len(runner.checks)} LAN event checks passed: {folder / 'quest-events-validation.json'}")


if __name__ == "__main__":
    main()
