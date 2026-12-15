"""Exercise the offline camp's read-only restore preflight in isolated Development game users."""

import argparse
import base64
import hashlib
import json
import re
from pathlib import Path

from verify_expedition_camp_restore import FIXTURES, NETWORK, Fixture, stamps
from verify_expedition_camp_snapshot import CampSnapshotRun
from verify_expedition_json_lan import guid
from verify_expedition_recovery import require


# (original fixture, expected contents of the actual UI feedback)
CASES = {
    "solo": ("solo", ("预检通过", "较新")),
    "host": ("host", ("预检通过", "较新")),
    "guest": ("guest", ("预检通过", "较新")),
    "three_slots": ("solo", ("预检通过", "一致")),
    "duplicate": ("solo", ("预检未通过", "角色")),
    "backup_only": ("solo", ("预检未通过",)),
    "foreign": ("host", ("预检未通过",)),
    "stale": ("solo", ("预检未通过",)),
    "active_ticket": ("guest", ("预检未通过",)),
    "conflicting_journal": ("host", ("预检未通过", "日志")),
    "independent_claim": ("host", ("预检未通过", "账本")),
}


def live_files(source, snapshot, slot):
    """Use the fixture identity and native slot naming, never a filename from an imported snapshot."""
    files = {f"LoadSlot_{slot}.json": snapshot.files["Profile"], source.key.name: source.key.read_bytes()}
    if "Ticket" in snapshot.files:
        run = guid(json.loads(snapshot.files["Ticket"])["Data"]["Expedition"])
        files[f"ExpeditionTicket_{source.character}.json"] = snapshot.files["Ticket"]
        files[f"ExpeditionCamp_{source.character}.json"] = snapshot.files["Camp"]
        if "HostJournal" in snapshot.files:
            files[f"ExpeditionRun_{run}.json"] = snapshot.files["HostJournal"]
    return files


def pending_claim(source):
    """Simulate interruption after publishing the old backpack ledger but before updating its owner."""
    def encode(kind, data):
        return json.dumps({"Format": "test_25d.SaveGame", "Version": 1,
                           "Class": "/Script/test_25d." + kind, "Data": data}).encode()

    player = json.loads(source.after.files["Profile"])["Data"]
    legacy = "PreflightQA_" + source.character
    digest = hashlib.sha1(legacy.encode("utf-16-le")).hexdigest().upper()
    bag = encode("BackpackPersistenceSaveGame", {"PlayerId": legacy, "Snapshot": player["Inventory"]})
    claim = encode("CharacterLegacyInventoryClaim", {
        "CharacterId": player["CharacterId"], "LegacyPlayerId": legacy,
        "LegacyBytes": base64.b64encode(bag).decode("ascii"),
    })
    return {f"ExpeditionInventoryClaim_{digest}.json": claim}


def inputs_for(case, fixtures):
    """Only alter the new test user's file set. Existing QA evidence remains immutable."""
    source = fixtures[CASES[case][0]]
    current, candidate = source.before, source.after
    if case == "three_slots":
        current = candidate
    elif case == "foreign":
        candidate = fixtures["guest"].after
    elif case == "stale":
        current, candidate = candidate, current
    files = live_files(source, current, 0)
    files[f"CampSnapshot_{source.character}.json"] = candidate.raw
    files[f"CampSnapshot_{source.character}.json.bak"] = current.raw
    if case == "three_slots":
        # The second slot holds an independent completed LAN expedition with its own journal.
        files.update(live_files(fixtures["host"], fixtures["host"].after, 1))
        files["LoadSlot_2.json"] = fixtures["guest"].before.files["Profile"]
    elif case == "backup_only":
        files["LoadSlot_2.json.bak"] = fixtures["guest"].before.files["Profile"]
    elif case == "independent_claim":
        files.update(pending_claim(source))
    elif case in ("active_ticket", "conflicting_journal"):
        prefix = "ExpeditionTicket_" if case == "active_ticket" else "ExpeditionRun_"
        backup, = source.directory.glob(prefix + "*.json.bak")
        raw = backup.read_bytes()
        row = json.loads(raw)["Data"]
        require(row["Expedition"] == json.loads(candidate.files["Ticket"])["Data"]["Expedition"],
                "The independent file must be from the same expedition")
        if case == "active_ticket":
            require(not row["bClosed"] and guid(row["Character"]) == source.character, "Expected an active ticket")
        else:
            require(any(not member["bAcknowledged"] for member in row["Members"]) and
                    all(member["bAcknowledged"] for member in json.loads(candidate.files["HostJournal"])["Data"]["Members"]),
                    "The original and candidate journal must have different acknowledgement sets")
        files[backup.stem] = raw
    return files, [current.generation, candidate.generation]


def add_file(directory, name, raw):
    """Create only a new regular file directly inside the isolated user."""
    path = directory / name
    require(path.resolve() == path and path.parent == directory, "Unexpected save path")
    with path.open("xb") as stream:
        stream.write(raw)


def exercise(trial, case, fixtures):
    actor, expected = CASES[case]
    source = fixtures[actor]
    files, generations = inputs_for(case, fixtures)
    player = trial.host
    player.profession = json.loads(files["LoadSlot_0.json"])["Data"]["Profession"]
    directory = trial.directories[player]
    require(directory.parents[4] == NETWORK and directory.resolve() == directory and not directory.exists(),
            "Expected a fresh case directory under the isolated probe root")
    directory.mkdir(parents=True)
    for name, raw in files.items():
        add_file(directory, name, raw)
    trial.report.update(mode="preflight", actor=actor, generations=generations,
                        fixture="Synthetic P0 snapshot files in a new offline user, with native selection of slot 0.")
    trial.characters[player] = source.character
    trial.enter_camp("preflight")
    # Start the observation window after opening the role. No file is allowed to change during preflight.
    baseline = stamps(directory)
    require(baseline.keys() == files.keys() and all((directory / name).read_bytes() == raw
                                                   for name, raw in files.items()), "Selection altered the test input")
    trial.open_page(player)
    button = "PreflightCampSnapshot"
    layout = player.command("layout_widgets", button)["recovery"].get(button, {})
    require(layout.get("fits"), f"Missing or clipped preflight action: {layout}")
    trial.checks["button"] = layout
    if case == "duplicate":
        # A second process could create another slot after the page opened. Never trust a cached success.
        trial.checks["before_change"] = trial.click(player, button, "预检通过", "较新")
        require(stamps(directory) == baseline, "First preflight wrote to the save directory")
        add_file(directory, "LoadSlot_2.json", files["LoadSlot_0.json"])
        baseline = stamps(directory)
    for key in ("initial", "repeated"):
        trial.checks[key] = trial.click(player, button, *expected)
        require(stamps(directory) == baseline, f"{case}: preflight wrote to the save directory")
    if case in ("solo", "three_slots", "conflicting_journal"):
        trial.capture("preflight")
    trial.return_home(player)
    player.stop(through_camp=True)
    require(stamps(directory) == baseline, f"{case}: a deferred write changed the original files")
    trial.checks.update(files_checked=len(baseline), bytes_and_mtimes_unchanged=True)
    trial.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", required=True, type=Path)
    parser.add_argument("--case", choices=CASES, action="append", help="Repeat to select cases, default all")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--rhi", choices=("d3d11", "d3d12"), default="d3d11")
    parser.add_argument("--no-screenshots", dest="screenshots", action="store_false")
    parser.set_defaults(lan=False, compact=True, short=True)
    args = parser.parse_args()
    if not re.fullmatch("[A-Za-z0-9_]{1,40}", args.run) or args.timeout <= 0:
        parser.error("Choose a fresh simple run name and positive timeout")
    args.game_exe = args.game_exe.resolve(strict=True)
    require(NETWORK.resolve(strict=True) == NETWORK, "Refuse redirected test paths")
    fixtures = {actor: Fixture(actor) for actor in FIXTURES}
    folder = NETWORK / args.run
    folder.mkdir()
    summary = {"run": args.run, "executable": str(args.game_exe), "passed": False, "checks": {}}
    failures = []
    try:
        for case in dict.fromkeys(args.case or CASES):
            subfolder = folder / case
            subfolder.mkdir()
            # UE requires the RoomProbeRun label to match the parent of this process's UserDir.
            trial = CampSnapshotRun(subfolder, argparse.Namespace(**{**vars(args), "run": case}))
            summary["checks"][case] = trial.report
            try:
                exercise(trial, case, fixtures)
            except Exception as error:
                # Other cases use disjoint fresh users and should still produce independent evidence.
                failures.append(case)
                trial.report["passed"] = False
                trial.report["error"] = str(error)
                print(f"{case} failed: {error}", flush=True)
            finally:
                trial.finish("result.json")
                require(all(stamps(f.directory) == f.original for f in fixtures.values()),
                        "Original P0 snapshot fixtures changed")
            if trial.report["passed"]:
                print(f"{case}: {trial.checks['initial']}", flush=True)
        require(not failures, f"Failed preflight cases in {folder}: {', '.join(failures)}")
        summary["passed"] = True
    finally:
        (folder / "camp-preflight.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"Read-only camp preflight passed in {folder}")


if __name__ == "__main__":
    main()
