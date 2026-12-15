"""Interrupt automatic checkpoint publishes in isolated solo or LAN play and verify the exact cold reload."""

import argparse
import hashlib
import json
import re
import time
from pathlib import Path
from uuid import UUID

from verify_expedition_economy import EconomyRun
from verify_expedition_guidance import text_box
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT, is_camp_menu


class AutosaveRun(EconomyRun):
    def __init__(self, folder, args):
        super().__init__(folder, args, seed=1551627514, veteran=False)
        self.solo = args.solo
        self.guest_leave = args.guest_leave
        self.discard = args.discard or self.guest_leave
        if self.solo:
            self.members = (self.host,)
        for member in self.members:
            member.viewport_size = (1920, 1080)
            member.layout_scale = 1.0
        self.report.update(mode="solo" if self.solo else "lan", discard_purchase=self.discard,
                           guest_leave=self.guest_leave, fixture=(
            "Isolated fresh profiles and a fixed chart. Position the party and kill real waves via the economy "
            "fixture. Block only the new journal's .json.pending path. Use actual retry and purchase buttons."))

    def launch(self, resume=False, *, label=None):
        """Reopen the same profile directories, with fresh command streams for the second launch."""
        suffix = label or ("resume" if resume else "first")
        if self.solo:
            self.host.start("solo_" + suffix, "host", floor_travel=True, expedition_build=True, economy=True)
            if resume:
                self.host.command("open_character")
            else:
                self.host.command("create_character", "SaveTest", self.host.profession)
            self.host.wait("solo camp", is_camp_menu)
        else:
            self.pair(suffix, new_profiles=not resume, floor_travel=True, expedition_build=True, economy=True)
        if not resume:
            self.host.command("economy_chart", str(self.seed))
        if not self.solo:
            self.lobby()
            return self.depart(resume=resume, chart=not resume)
        self.host.command("click", "ExpeditionRecordButton" if resume else "CampCartographerButton")
        self.host.command("click", "ResumeExpedition" if resume else "ChartDepartureButton")
        return (self.ready(self.host, 0, 1),)

    @staticmethod
    def disabled(probe, button):
        probe.send("run_click", button)
        state = probe.wait(f"{button} rejected", lambda s: s.get("last_id") == probe.command_id)
        require(state.get("command_error") == "Run button missing, hidden or disabled: " + button,
                f"{probe.role} could still activate {button}")

    def notice(self, probe, blocked, expected=""):
        """Wait for replication and a Slate layout pass, not a fixed delay after the command."""
        until = time.monotonic() + min(self.timeout, 10)
        while time.monotonic() < until:
            view = probe.command("layout_widgets", "AutosaveNotice,RetryExpeditionSave")["recovery"]
            notice = view.get("AutosaveNotice", {})
            retry = view.get("RetryExpeditionSave", {}).get("fits", False)
            text = notice.get("text", "")
            if (blocked and notice.get("fits") and "保存失败" in text and "重试" in text
                    and expected in text and retry == (probe is self.host)):
                if probe is self.guest:
                    require("房主" in text and "暂存文件" not in text, "Guest saw a private disk error")
                return text
            if not blocked and not notice.get("fits") and not retry:
                return
        raise AssertionError(f"{probe.role}: expected blocked={blocked}, got {view}")

    def checkpoint(self):
        data = json.loads(self.journal.read_text(encoding="utf-8-sig"))["Data"]
        point = data["Floor"]
        require(UUID(data["Expedition"]) == self.expedition
                and point["SafeRoom"] == point["RuntimeState"]["Data"]["SafeRoom"],
                "Checkpoint and nested state disagree")
        return point

    def published(self, before, destination):
        """The director consumes the retry on a later tick. Wait for disk and HUD rather than the click."""
        self.notice(self.host, False)
        until = time.monotonic() + min(self.timeout, 10)
        while time.monotonic() < until:
            point = self.checkpoint()
            if int(point["Revision"]) != int(before["Revision"]):
                require(int(point["Revision"]) == int(before["Revision"]) + 1 and point["SafeRoom"] == destination,
                        f"Expected exactly one new revision at {destination}, got {point['Revision']} at {point['SafeRoom']}")
                return point
            time.sleep(0.05)
        raise AssertionError(f"No checkpoint published at {destination}")

    def refused_save(self, stage, trigger, destination, *, discard=False):
        """Check two refused writes against the original bytes. Only a real host click can publish."""
        original = self.journal.read_bytes()
        before = self.checkpoint()
        evidence = self.checks[stage] = {"before": int(before["Revision"]), "old_room": before["SafeRoom"],
                                        "old_sha256": hashlib.sha256(original).hexdigest()}
        pending = self.journal.with_suffix(".json.pending")
        pending.mkdir()
        try:
            trigger()
            evidence["notices"] = {p.profession: self.notice(p, True) for p in self.members}
            stage_name = {"before_encounter": "开战前", "after_encounter": "清房后",
                          "after_elite": "清房后", "after_purchase": "房间操作后", "after_rest": "房间操作后"}[stage]
            require(all(stage_name in text for text in evidence["notices"].values()), f"Wrong warning at {stage}")
            if not self.solo:
                self.disabled(self.guest, "RetryExpeditionSave")
            require(self.journal.read_bytes() == original, f"{stage}: failed write advanced the journal")
            self.host.command("run_click", "RetryExpeditionSave")
            # Each call requests a new layout sample on a separate probe tick after the retry request.
            for _ in range(2):
                for probe in self.members:
                    self.notice(probe, True)
                    probe.wait("held at the original checkpoint", lambda s:
                               s.get("world") == "L_RoguelikeRun" and s.get("run_exploring")
                               and s.get("expedition") and UUID(s["expedition"]) == self.expedition
                               and not s.get("can_interact"))
                require(self.journal.read_bytes() == original, f"{stage}: blocked retry changed committed bytes")
        finally:
            pending.rmdir()
        if discard and self.guest_leave:
            # The host is still holding the guest's uncommitted purchase. Departure must cancel that candidate.
            self.guest.command("run_click", "AskToLeaveExpedition")
            evidence["guest_warning"] = text_box(self.guest, "LeaveExpeditionWarning", before["SafeRoom"],
                                                 "暂离", "中断", "重试", "丢失")
            self.guest.command("run_click", "ConfirmLeaveExpedition")
            self.guest.wait("guest back in camp", is_camp_menu)
            failed = self.host.wait("host retires the incomplete party",
                                    lambda s: "原队员已离开" in s.get("run_failure", ""), allow_run_failure=True)
            evidence["host_notice"] = failed["run_failure"]
            self.host.send("run_click", "RetryExpeditionSave")
            denied = self.host.wait("host retry retired", lambda s: s.get("last_id") == self.host.command_id,
                                    allow_run_failure=True)
            require(denied.get("command_error") == "Run button missing, hidden or disabled: RetryExpeditionSave",
                    "The host could still retry for a missing guest")
            require(self.journal.read_bytes() == original, "Guest departure advanced the last committed journal")
            return before
        if discard:
            # Simulate another writer publishing a byte-distinct, still readable copy of this test journal.
            # The queued retry must keep the original expected bytes instead of adopting the intervening write.
            changed = original + b"\n"
            self.journal.write_bytes(changed)
            self.host.command("run_click", "RetryExpeditionSave")
            evidence["conflict"] = self.notice(self.host, True, "存档已发生变化")
            require(self.journal.read_bytes() == changed, "A stale retry overwrote the intervening write")
            self.host.command("run_click", "AskToLeaveExpedition")
            evidence["discard_warning"] = text_box(
                self.host, "LeaveExpeditionWarning", before["SafeRoom"], "不再保存", "交易", "丢失", "继续")
            self.host.command("run_click", "CancelLeaveExpedition")
            self.notice(self.host, True)
            self.host.command("run_click", "AskToLeaveExpedition")
            self.host.command("run_click", "ConfirmLeaveExpedition")
            for member in self.members:
                member.wait("back in camp", is_camp_menu)
            require(self.journal.read_bytes() == changed, "Discarding a purchase advanced the journal")
            return before
        self.host.command("run_click", "RetryExpeditionSave")
        point = self.published(before, destination)
        evidence.update(after=int(point["Revision"]), new_room=point["SafeRoom"])
        return point

    def fight(self, room, count):
        """Defeat exactly the authored waves. Additional waves must not be needed to publish a clear."""
        waves = []
        until = time.monotonic() + self.timeout
        while len(waves) < count and time.monotonic() < until:
            wave = self.host.command("economy_wave", room)["recovery"]
            if wave["ready"]:
                waves.append(wave["wave"])
        require(waves == list(range(1, count + 1)), f"Unexpected waves at {room}: {waves}")
        self.checks[room + "_waves"] = waves

    def verify_ledger(self, point, earned, rooms, purchase=None):
        """Cross-check the persistent personal ledgers against what each actual client received."""
        saved = point["RuntimeState"]["Data"]
        rows = {UUID(m["Character"]): m for m in saved["Members"]}
        require(len(rows) == len(self.members), "Checkpoint lost a participant")
        for probe, character in self.characters.items():
            row = rows[character]
            ledger = row["Economy"]
            bought = purchase is not None and probe is self.members[-1]
            coins = earned - (purchase["price"] if bought else 0)
            potions = sum(item["Quantity"] for item in row["Inventory"]["Slots"]
                          if item["ItemDefinitionId"] == "BackpackItem:HealthPotion")
            require(ledger["Balance"] == coins and sorted(ledger["ClearedRooms"]) == sorted(rooms)
                    and row["Quests"]["Roads"] == ["1:" + rooms[0]] and row["Quests"]["bElite"] == (len(rooms) == 2)
                    and potions == int(bought) and ledger["PurchasedOffers"] == ([purchase["offer"]] if bought else []),
                    f"{probe.role}: wrong clear credit, shop debit or purchase: {ledger}, potions={potions}")
            self.sample(lambda s: s["coins"] == coins and s["health_potions"] == potions
                        and s["orbs"] == len(rooms) - 1, probe, "Live wallet differs from the checkpoint")
            self.notice(probe, False)

    def open_chart(self):
        """Bind the isolated host journal to the party reported by the actual expedition."""
        initial = self.launch()
        self.characters = {p: UUID(s["character"]) for p, s in zip(self.members, initial)}
        self.expedition = UUID(initial[0]["expedition"])
        self.journal = self.folder / "User-host/Saved/SaveGames" / f"ExpeditionRun_{self.expedition.hex.upper()}.json"
        require(self.journal.resolve(strict=True).is_relative_to(self.folder.resolve()), "Unexpected journal path")
        layout = self.host.command("economy_route")["recovery"]
        require(layout["seed"] == self.seed, "Expected the calibration layout")
        self.floors.append(layout)
        return initial, layout

    def verify(self):
        initial, layout = self.open_chart()
        normal, elite, merchant = [next(r for r in layout["route"] if r["role"] == role and not r["bounty"])
                                   for role in ("Combat", "Elite", "Merchant")]
        entrance = self.checkpoint()["SafeRoom"]
        room = normal["id"]
        pre = self.refused_save("before_encounter", lambda: self.host.command("economy_move", room), entrance)
        normal_clear = self.refused_save("after_encounter", lambda: self.fight(room, 2), room)
        require(int(normal_clear["Revision"]) == int(pre["Revision"]) + 1, "Pre-combat retry saved twice")
        earned = layout["combat_coins"] + normal.get("bonus", 0)
        self.verify_ledger(normal_clear, earned, [room])

        self.go(elite)
        self.host.wait("elite room engaged", lambda s: not s.get("run_exploring"))
        elite_clear = self.refused_save("after_elite", lambda: self.fight(elite["id"], 1), elite["id"])
        earned += layout["elite_coins"] + elite.get("bonus", 0)
        rooms = [room, elite["id"]]
        self.verify_ledger(elite_clear, earned, rooms)
        self.go(merchant)
        index, offer = next((i, o) for i, o in enumerate(layout["offers"]) if o["item"] == "HealthPotion")
        purchase = {"price": offer["price"], "offer": f"{merchant['id']}_Offer_{index}"}
        button = f"RegionalOffer{index}"
        buyer = self.members[-1]

        def buy():
            buyer.command("run_click", button)
            self.sample(lambda s: s["health_potions"] == 1 and s["coins"] == earned - offer["price"],
                        buyer, "The service did not deliver and debit before its save failed")

        committed = self.refused_save("after_purchase", buy, merchant["id"], discard=self.discard)
        if not self.discard:
            self.verify_ledger(committed, earned, rooms, purchase)
            self.disabled(buyer, button)
        self.checks["purchase"] = {**purchase, "buyer": buyer.profession, "earned": earned}

        # No ordinary camp save here. It could hide a broken service checkpoint.
        for probe in reversed(self.members):
            probe.stop()
        resumed = self.launch(resume=True)
        for old, new in zip(initial, resumed):
            require(all(old[k] == new[k] for k in ("character", "expedition", "seed", "generation_digest"))
                    and old["world_run"] != new["world_run"] and new["current_room"] == committed["SafeRoom"],
                    "Cold resume did not return the original party to the last committed room")
        require(resumed[0]["checkpoint_revision"] == int(committed["Revision"]), "Unexpected extra save on retry")
        self.verify_ledger(self.checkpoint(), earned, rooms, None if self.discard else purchase)
        self.go(merchant)
        if self.discard:
            buy()
            self.verify_ledger(self.published(committed, merchant["id"]), earned, rooms, purchase)
        self.disabled(buyer, button)
        self.checks["cold_resume"] = {"room": committed["SafeRoom"], "revision": resumed[0]["checkpoint_revision"]}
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
    exit_mode = parser.add_mutually_exclusive_group()
    exit_mode.add_argument("--discard", action="store_true",
                           help="Return without saving the blocked purchase, reopen the prior checkpoint and buy once")
    exit_mode.add_argument("--guest-leave", action="store_true",
                           help="Leave as the guest during the blocked purchase and regroup from the prior checkpoint")
    args = parser.parse_args()
    if args.guest_leave and args.solo:
        parser.error("--guest-leave requires LAN")
    if not re.fullmatch(r"[A-Za-z0-9_]{1,48}", args.run) or args.timeout <= 0:
        parser.error("Use a fresh isolated run name and a positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    trial = AutosaveRun(folder, args)
    try:
        trial.verify()
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("autosave.json")
    print(f"Automatic checkpoint recovery passed in {folder}")
