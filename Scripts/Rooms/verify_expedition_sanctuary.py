"""Walk the selected pawn through the real sanctuary, rescue a resident and launch solo / LAN expeditions."""

import argparse
import math
import re
import time
from pathlib import Path

from verify_expedition_quests import QuestRun
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


CAMP = "L_Sanctuary"
LOBBY = "RoomLobby"
DEPARTURE = ("SanctuarySolo", "SanctuaryCreate", "SanctuaryJoin", "SanctuaryRecord", "SanctuaryBack")


class Sanctuary(QuestRun):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.options = args
        self.characters = {}
        self.pawns = {}
        for p in self.members:
            # The regression suite may opt into a menu at spawn. This scenario must see normal player entry.
            p.walk_in_camp = True
            if args.compact:
                p.viewport_size = (1366, 768)
                p.layout_scale = 1.25
        self.report.update(
            mode="entry" if args.entry_only else "solo" if args.solo_only else "lan" if args.lan_only else "solo_lan",
            viewport=self.host.viewport_size, scale=self.host.layout_scale, characters=self.characters,
            fixture=("Isolated Development saves. Open slot 0 through the load screen. Move only by directional key "
                     "presses in camp, interact at measured stations and use real menu buttons. In the expedition "
                     "only, the economy fixture positions the party and clears an ordinary and an elite encounter. "
                     "The LAN pair uses the generated password, lobby readiness and normal start controls."))

    def capture(self, p, name):
        """Keep a complete frame from the owning viewport, never the previous screenshot."""
        if not self.options.screenshots:
            return
        self.capture_camp_frame(p, name)

    def verify_pawn(self, p, state, *, bind=False):
        """Across a menu transition even a replacement pawn of the same class is a regression."""
        data = state["sanctuary"]
        require(state.get("character") and state["character"] == self.characters.setdefault(
            p.profession, state["character"]), f"{p.role}: selected character changed")
        require(state.get("has_pawn") and data.get("owned") and data.get("pawn")
                and data.get("pawn_id") and data.get("legacy_preview") is False
                and data.get("players") == (2 if state["world"] == LOBBY else 1)
                and state.get("local_stander") == (p.profession == "Stander"),
                f"{p.role}: incorrect possession or duplicate preview: {data}")
        if bind:
            self.pawns[p] = (data["pawn_id"], data["pawn"])
        require(self.pawns[p] == (data["pawn_id"], data["pawn"]), f"{p.role}: pawn replaced: {data}")
        return data

    def arrival(self, p, label, *, lobby=False):
        """Wait for travel, class resolution, replication and possession before injecting any key."""
        world = LOBBY if lobby else CAMP
        expected = 2 if lobby else 1
        state = p.wait(f"{p.role}: possessed player in {world}", lambda s: s.get("world") == world
                       and not s.get("busy") and s.get("character") and s.get("has_pawn")
                       and s.get("sanctuary", {}).get("owned") and s["sanctuary"].get("players") == expected
                       and s["sanctuary"].get("walking") == (not lobby)
                       and (lobby or s["sanctuary"].get("focused")))
        require(not state.get("error"), f"{label}: {state.get('error')}")
        data = self.verify_pawn(p, state, bind=True)
        self.checks[label] = {"world": world, "character": state["character"], **data}
        return data

    def start(self, p, *, reopen=False, network=False):
        user = "host" if p is self.host else "guest"
        suffix = "_lan" if network else "_reopen" if reopen else "_sanctuary"
        p.start(user + suffix, user,
                floor_travel=True, expedition_build=True, economy=True)
        if reopen:
            p.command("open_character")
        else:
            p.command("create_character", "Camp" + p.profession, p.profession)
        data = self.arrival(p, p.role)
        require(data["station"] in ("", "None"), f"Spawn already inside an interaction: {data}")
        self.capture(p, p.role)

    def controls(self, p, *names):
        """Require active, unclipped controls, including the buttons opened by proximity interaction."""
        state = p.command("layout_widgets", ",".join(names))
        data = self.verify_pawn(p, state)
        view = state["recovery"]
        require(not data["walking"] and (view["width"], view["height"]) == p.viewport_size
                and abs(view["scale"] - p.layout_scale) < .001
                and all(view.get(name, {}).get("fits") for name in names),
                f"{p.role}: expected menu controls {names}, got {view}, pawn {data}")
        return view

    def walk(self, p, station=None):
        state = p.wait("restored walking controls", lambda s: not s.get("busy")
                       and s.get("sanctuary", {}).get("walking") and s["sanctuary"].get("focused")
                       and not s["sanctuary"].get("moving"))
        data = self.verify_pawn(p, state)
        require(not station or data["station"] == station,
                f"{p.role}: expected to stand at {station}, got {data}")
        return data

    def hold(self, p, direction, reached):
        """Release from the first matching position sample, accounting for the probe's own polling cadence."""
        p.send("camp_keys", direction + "_down")
        start = time.monotonic()
        moving = False
        last = None
        try:
            while time.monotonic() - start < min(9, self.timeout):
                state = p.read_state()
                if state.get("last_id") == p.command_id:
                    require(not state.get("command_error"), f"{p.role}: {state.get('command_error')}")
                    last = self.verify_pawn(p, state)
                    moving |= bool(last["moving"])
                    if reached(last):
                        break
                time.sleep(.02)
            else:
                raise TimeoutError(f"{p.role}: no progress toward {direction} from {last}")
        finally:
            p.command("camp_keys", direction + "_up")
        result = self.walk(p)
        require(moving, f"{p.role}: no CharacterMovement while walking {direction}: {last}")
        return result

    def approach(self, p, direction, station):
        before = self.walk(p)
        after = self.hold(p, direction, lambda row: row["station"] == station)
        require(after["station"] == station
                and math.hypot(before["x"] - after["x"], before["y"] - after["y"]) > 50,
                f"{p.role}: {direction} did not move the owned pawn to {station}: {before} -> {after}")
        return after

    def menu(self, p):
        p.command("camp_keys", "leave")
        state = p.wait("Escape opens the options menu",
                       lambda s: s.get("page") == 0 and s.get("sanctuary", {}).get("walking") is False)
        self.verify_pawn(p, state)

    def open_departure(self, p):
        self.checks[p.role + "_approach"] = self.approach(p, "forward", "Departure")
        p.command("camp_keys", "interact")
        self.checks[p.role + "_mechanism"] = self.controls(p, *DEPARTURE)
        self.capture(p, p.role + "_mechanism")

    def visit_courier(self, p):
        self.checks["courier"] = self.approach(p, "left", "Courier")
        self.capture(p, "courier")
        p.command("camp_keys", "interact")
        self.controls(p, "QuestBack", "CampSuppliesButton")
        self.checks["courier_service"] = self.balance(p, 0, 0, False, 0)
        p.command("click", "QuestBack")
        self.walk(p, "Courier")

    def solo(self):
        p = self.host
        self.members = (p,)
        self.start(p)
        require(self.checks[p.role]["residents"] == ["Courier"], "A new character should only see the courier")
        p.command("camp_keys", "interact")
        require(self.walk(p)["station"] in ("", "None"), "An out-of-range interaction opened a service")
        self.menu(p)
        p.command("click", "ExpeditionPreferencesButton")
        self.checks["options"] = self.controls(p, "ReturnFromPreferences")
        p.command("click", "ReturnFromPreferences")
        p.command("click", "ExploreCamp")
        self.walk(p)
        self.visit_courier(p)
        # Walk back to the centre aisle. Allow room for one more movement tick after sending key-up.
        self.hold(p, "right", lambda row: row["y"] >= -170)
        self.open_departure(p)
        p.command("click", "SanctuaryJoin")
        self.controls(p, "JoinRoomButton", "ReturnToMultiplayerButton")
        p.command("click", "ReturnToMultiplayerButton")
        self.controls(p, *DEPARTURE)
        p.command("click", "SanctuaryRecord")
        self.controls(p, "BackFromRecord")
        p.command("click", "BackFromRecord")
        self.checks["departure_return"] = self.controls(p, *DEPARTURE)
        p.command("click", "SanctuaryBack")
        self.checks["resume_walk"] = self.walk(p, "Departure")
        if self.options.entry_only:
            p.stop()
            return

        p.command("camp_keys", "interact")
        self.controls(p, *DEPARTURE)
        p.command("click", "SanctuarySolo")
        initial = p.ready("solo")
        require(initial["character"] == self.characters[p.profession], "Solo expedition changed character")
        self.checks["solo"] = initial
        layout = p.command("economy_route")["recovery"]
        self.clear_room(layout, self.room(layout, "Combat"))
        self.action(p, "找回绘图师")
        p.command("run_click", "ResidentQuest")
        self.clear_room(layout, self.room(layout, "Elite"))
        p.wait("one unsettled orb", lambda state: state.get("orbs") == 1)
        self.go(self.room(layout, "Rest"))
        p.command("run_click", "ExtractExpedition")
        self.arrival(p, "extraction")
        # Exercise actual settlement and a purchase from the NPC. A visible preview alone cannot prove commit.
        self.approach(p, "left", "Courier")
        p.command("camp_keys", "interact")
        self.checks["earned"] = self.balance(p, 2, 1, False, 1)
        p.command("click", "QuestOrb")
        p.command("click", "QuestConfirm")
        self.checks["courier_purchase"] = self.balance(p, 0, 2, False, 1)
        p.command("click", "QuestBack")
        self.walk(p, "Courier")
        self.menu(p)
        p.stop(through_camp=True)

        self.start(p, reopen=True)
        # The solid astrolabe blocks the centre line. Take the aisle between it and the courier.
        self.hold(p, "left", lambda row: row["y"] <= -120)
        corner = self.hold(p, "forward", lambda row: row["x"] >= 220)
        # At low frame rates releasing the second key can already put the pawn in interaction range.
        if corner["station"] != "Cartographer":
            self.hold(p, "left", lambda row: row["station"] == "Cartographer")
        self.checks["rescued_station"] = self.walk(p, "Cartographer")
        require(sorted(self.checks["rescued_station"]["residents"]) == ["Cartographer", "Courier"],
                "Rescued cartographer was missing or another resident appeared too early")
        self.capture(p, "rescued-cartographer")
        p.command("camp_keys", "interact")
        self.checks["rescued_service"] = self.controls(p, "ChartReadiness", "ChartOffers", "ReturnFromChartButton")
        self.capture(p, "cartographer-service")
        p.command("click", "ReturnFromChartButton")
        self.walk(p, "Cartographer")
        self.menu(p)
        p.stop(through_camp=True)

    def lan(self):
        self.members = (self.host, self.guest)
        self.start(self.host, reopen=not self.options.lan_only, network=True)
        self.start(self.guest, network=True)
        require(len(set(self.characters.values())) == 2, "Both profiles must have distinct identity")
        for p in self.members:
            self.open_departure(p)
        self.host.command("click", "SanctuaryCreate")
        room = self.host.wait("central mechanism created a listen lobby",
                              lambda s: s.get("world") == LOBBY and s.get("is_owner")
                              and s.get("password") and not s.get("busy"))
        self.guest.command("click", "SanctuaryJoin")
        self.controls(self.guest, "JoinRoomButton", "ReturnToMultiplayerButton")
        self.guest.command("input", room["password"], "JoinPassword")
        self.guest.command("click", "JoinRoomButton")
        for p in self.members:
            p.wait("both party members reached the lobby",
                   lambda s: s.get("world") == LOBBY and sorted(s.get("players", [])) == ["CampMage", "CampStander"])
            self.arrival(p, p.profession + "_lobby", lobby=True)
        for p in self.members:
            p.command("click", "ExploreLobbyCamp")
            self.checks[p.profession + "_lobby_walk"] = self.walk(p)
        guest_at = self.approach(self.guest, "forward", "Departure")
        self.checks["guest_lobby_approach"] = guest_at
        def same_location(state):
            host = state.get("sanctuary", {})
            return (host.get("peer_pawn") == guest_at["pawn"] and
                    math.hypot(host["peer_x"] - guest_at["x"], host["peer_y"] - guest_at["y"]) < 10)
        witness = self.host.wait("server observes the guest walking to the dial", same_location)
        self.checks["server_observed_guest"] = self.verify_pawn(self.host, witness)
        require(guest_at["residents"] == ["Courier"], "Guest inherited the host's rescue progress")
        if not self.options.lan_only:
            require("Cartographer" in witness["sanctuary"]["residents"], "Joining a room hid a rescued NPC")
        self.capture(self.guest, "lobby-both")
        self.guest.command("camp_keys", "interact")
        self.host.command("camp_keys", "leave")
        for p in self.members:
            self.controls(p, "LeaveRoomButton")
        host, guest = self.depart()
        for p, state in zip(self.members, (host, guest)):
            require(state["character"] == self.characters[p.profession]
                    and state["local_stander"] == (p.profession == "Stander"),
                    f"{p.role}: wrong character or profession in expedition")
            self.checks[p.profession + "_joined"] = {
                key: state[key] for key in ("net_mode", "character", "generation_participants", "expedition",
                                            "world_run", "generation_digest", "local_stander")}
        if not self.options.lan_only:
            self.host.wait("host brought both orbs from solo", lambda s: s.get("orbs") == 2)
            self.guest.wait("no grant to the guest", lambda s: s.get("orbs") == 0)
            self.checks["personal_orbs_on_departure"] = {"host": 2, "guest": 0}
        layout = self.host.command("economy_route")["recovery"]
        self.go(self.room(layout, "Rest"))
        for p in self.members:
            p.command("run_click", "ExtractExpedition")
        for p in self.members:
            self.arrival(p, p.profession + "_home")
            self.menu(p)
            p.stop(through_camp=True)

    def verify(self):
        if not self.options.lan_only:
            self.solo()
        if not (self.options.solo_only or self.options.entry_only):
            self.lan()
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", help="A fresh run name for the isolated profiles and observations")
    parser.add_argument("--game-exe", type=Path, help="Development game executable, defaults to UnrealEditor -game")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--compact", action="store_true", help="Use 1366 x 768 at 125%% UI scale")
    parser.add_argument("--screenshots", action="store_true")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--entry-only", action="store_true", help="Stop after reaching the mechanism and its menus")
    mode.add_argument("--solo-only", action="store_true", help="Also extract, reload and visit the rescued cartographer")
    mode.add_argument("--lan-only", action="store_true", help="Two fresh profiles with separate user directories")
    parser.set_defaults(short=True)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0:
        parser.error("Expected a fresh run name and a positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    run = Sanctuary(folder, args)
    try:
        run.verify()
    except Exception as error:
        run.report["error"] = str(error)
        raise
    finally:
        run.finish("sanctuary-validation.json")
    print(f"{len(run.checks)} sanctuary checks passed in {folder}")


if __name__ == "__main__":
    main()
