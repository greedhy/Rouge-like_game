"""Exercise the camp commission shop through real UI clicks with a blocked profile JSON staging path."""

import argparse
import hashlib
import re
from pathlib import Path

from verify_expedition_guidance import text_box
from verify_expedition_json_lan import guid, int64, read_slot
from verify_expedition_quests_solo import SoloQuests
from verify_expedition_recovery import require
from verify_expedition_resume import ROOT


class ExchangeFaults(SoloQuests):
    def __init__(self, folder, args):
        super().__init__(folder, args)
        self.profile = folder / "User-host/Saved/SaveGames/LoadSlot_0.json"
        self.backup = self.profile.with_suffix(".json.bak")
        self.pending = self.profile.with_suffix(".json.pending")
        self.report.update(fixture=(
            "One fresh solo Mage. Script room movement and wave damage, then earn marks by three elite "
            "extractions. Use camp buttons for every purchase. Block only this test profile's staging "
            "path with an empty directory. No save edits, grants, or LAN session."
        ))

    def inspect(self, marks, orbs, permit, generation):
        """Check both the rendered shop and the independently persisted JSON account."""
        view = self.balance(self.host, marks, orbs, permit, 3)
        data = read_slot(self.profile.parent, "LoadSlot_0")
        account = data["QuestAccount"]
        actual = int64(data["InventoryGeneration"])
        require(guid(data["CharacterId"]) == guid(self.checks["character"]), "Shop loaded a different profile")
        require(actual == generation and int64(account["Marks"]) == marks and account["SuccessfulRuns"] == 3
                and account["bSupplyPermit"] is permit and data["ElementOrbs"] == orbs,
                f"Saved shop state differs from {view}: generation {actual}, {account}, orbs {data['ElementOrbs']}")
        return {**view, "generation": actual, "marks": marks, "orbs": orbs, "permit": permit,
                "sha256": hashlib.sha256(self.profile.read_bytes()).hexdigest()}

    def purchase(self, button, before, after, *, inject):
        """One preview authorizes one click. A refused write must consume that preview, not the marks."""
        evidence = self.checks[button if inject else "second_orb"] = {}
        original = self.profile.read_bytes()
        previous = self.backup.read_bytes()
        preview = (f"花费 {before[0] - after[0]} 枚印记", f"兑换后剩余 {after[0]} 枚印记",
                   "永久解锁双份补给" if button == "QuestPermit" else "获得 1 枚元素球")
        if inject:
            self.host.command("click", button)
            evidence["preview"] = text_box(self.host, "QuestFeedback", *preview)
            # Only remove the directory created here. Never unlink any existing file or pending write.
            self.pending.mkdir()
            try:
                self.host.command("click", "QuestConfirm")
                evidence["refusal"] = text_box(self.host, "QuestFeedback", "暂存文件", "重试")
                self.require_disabled(self.host, "QuestConfirm")
                evidence["after_refusal"] = self.inspect(*before)
                require(self.profile.read_bytes() == original and self.backup.read_bytes() == previous,
                        f"{button}: failed write changed the main profile or its backup")
            finally:
                self.pending.rmdir()

            if button == "QuestPermit":
                self.host.command("click", "QuestBundle")
                evidence["bundle_locked"] = text_box(self.host, "QuestFeedback", "请先解锁双份补给许可")
                self.require_disabled(self.host, "QuestConfirm")

        self.host.command("click", button)
        evidence["confirmed_preview"] = text_box(self.host, "QuestFeedback", *preview)
        require(self.profile.read_bytes() == original and self.backup.read_bytes() == previous,
                f"{button}: preview wrote to disk")
        self.host.command("click", "QuestConfirm")
        evidence["success"] = text_box(self.host, "QuestFeedback", "兑换成功")
        self.require_disabled(self.host, "QuestConfirm")
        evidence["after_confirm_and_repeat_click"] = self.inspect(*after)
        require(self.backup.read_bytes() == original and not self.pending.exists(),
                f"{button}: prior profile not preserved or staging file left behind")

    def verify(self):
        self.launch_solo("exchange", fresh=True)
        # 3 x 2 marks plus the three-run milestone. Even after buying both offers there is enough
        # money for a second permit, so insufficient funds cannot mask duplicate purchases.
        for index in range(3):
            self.clear_elite(f"elite_{index + 1}", index)
            self.extract(self.room(self.floors[-1], "Rest"))
        player = self.host
        player.command("click", "CampQuests")
        generation = int64(read_slot(self.profile.parent, "LoadSlot_0")["InventoryGeneration"])
        require(generation > 0, "Extraction did not publish inventory")
        initial = (9, 3, False, generation)
        orb = (7, 4, False, generation + 1)
        permit = (4, 4, True, generation + 2)
        final = (2, 5, True, generation + 3)
        self.checks["earned"] = self.inspect(*initial)
        self.purchase("QuestOrb", initial, orb, inject=True)
        self.purchase("QuestPermit", orb, permit, inject=True)
        player.command("click", "QuestBack")
        player.stop(through_camp=True)

        self.launch_solo("exchange_cold")
        player.command("click", "CampQuests")
        self.checks["cold_readback"] = self.inspect(*permit)
        committed = self.profile.read_bytes()
        player.command("click", "QuestBundle")
        self.checks["bundle_available"] = text_box(player, "QuestFeedback", "获得 2 枚元素球")
        # A rejected permit preview must also clear the previous valid bundle selection.
        player.command("click", "QuestPermit")
        self.checks["repeat_permit"] = text_box(player, "QuestFeedback", "当前角色已永久解锁双份补给")
        self.require_disabled(player, "QuestConfirm")
        require(self.profile.read_bytes() == committed, "Rejected permit or unconfirmed bundle changed the profile")
        self.purchase("QuestOrb", permit, final, inject=False)
        player.command("click", "QuestBack")
        player.stop(through_camp=True)
        self.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path, help="Packaged Development game executable")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--timeout", type=int, default=120)
    parser.set_defaults(short=True, screenshots=False)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_]{1,64}", args.run) or args.timeout <= 0:
        parser.error("Invalid run identifier or timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    folder = ROOT / "Saved/Rooms/Network" / args.run
    folder.mkdir(parents=True, exist_ok=False)
    runner = ExchangeFaults(folder, args)
    try:
        runner.verify()
    except Exception as error:
        runner.report["error"] = str(error)
        raise
    finally:
        runner.finish("exchange-faults.json")
    print(f"Camp exchange refusals, retries and cold readback passed: {folder / 'exchange-faults.json'}")


if __name__ == "__main__":
    main()
