"""Cold-open the three known QA rehearsal results in fresh, separate Development game users."""

import argparse
import json
import re
import shutil
from pathlib import Path

from verify_expedition_camp_restore import Fixture, NETWORK, check_output, stamps
from verify_expedition_camp_snapshot import CampSnapshotRun
from verify_expedition_json_lan import guid
from verify_expedition_recovery import require


def materialize(folder, report, actor, destination):
    """Accept only completed synthetic outputs that still match the independent P0 snapshots byte-for-byte."""
    case = report["checks"][actor]
    operation = case["operation"]
    require(case["passed"] and case["actor"] == actor and case["steps"][-2:] == ["Completed", "AlreadyApplied"]
            and re.fullmatch("[A-F0-9]{32}", operation), "Missing completion or replay evidence")
    output = folder / ("CampRestoreQA_" + operation) / "Saved/CampRestoreRehearsals" / operation
    source = Fixture(actor)
    expected = {"Before.json": source.before.raw, "After.json": source.after.raw}
    expected.update({role + ".bytes": raw for role, raw in source.after.files.items()})
    check_output(output, expected, {}, "Completed")
    character = source.character
    expedition = guid(json.loads(source.after.files["Ticket"])["Data"]["Expedition"])
    names = {"Profile": "LoadSlot_0.json", "Ticket": f"ExpeditionTicket_{character}.json",
             "Camp": f"ExpeditionCamp_{character}.json", "HostJournal": f"ExpeditionRun_{expedition}.json"}
    require(destination.parents[3] == NETWORK and not destination.exists(),
            "Only a new isolated user can receive the QA files")
    destination.mkdir(parents=True, exist_ok=False)
    require(destination.resolve(strict=True) == destination, "Redirected output path")
    # Copy the actual replayed bytes. The candidate and original key are independent checks for the camp UI.
    for role in source.after.files:
        shutil.copyfile(output / (role + ".bytes"), destination / names[role])
    shutil.copyfile(output / "After.json", destination / f"CampSnapshot_{character}.json")
    shutil.copyfile(source.key, destination / source.key.name)
    return character, expedition


def verify(trial, source, report):
    trial.report.update(fixture="Development test profiles rebuilt exclusively under a new UserDir from sealed "
                                "QA working copies. Open the characters through the camp and verify original receipts.",
                        rehearsal=source.name)
    actors = ("host", "guest") if trial.lan else ("solo",)
    runs = set()
    originals = {}
    for probe, actor in zip(trial.members, actors, strict=True):
        directory = trial.directories[probe]
        character, expedition = materialize(source, report, actor, directory)
        trial.characters[probe] = character
        runs.add(expedition)
        originals[probe] = stamps(directory)
    require(len(runs) == 1, "Party receipt IDs differ")
    trial.enter_camp("cold")
    for probe in trial.members:
        trial.open_page(probe)
        manifest = trial.inspect_bundle(probe, expedition)
        balance = ("元素球 1 枚", "印记 2 枚") if trial.lan else ("元素球 2 枚", "印记 0 枚")
        message = trial.click(probe, "VerifyCampSnapshot", "核验通过", *balance, "远征收据 1 份")
        trial.checks[probe.profession] = {"manifest": manifest, "text": message}
        if probe is trial.host:
            trial.capture("restore-verified")
        trial.return_home(probe)
    for probe in reversed(trial.members):
        probe.stop(through_camp=True)
        require(stamps(trial.directories[probe]) == originals[probe],
                "Selecting or closing a restored profile changed its files")
    trial.report["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("rehearsal")
    parser.add_argument("--game-exe", required=True, type=Path)
    parser.add_argument("--lan", action="store_true")
    parser.set_defaults(timeout=100, rhi="d3d11", compact=True, screenshots=True, short=True)
    args = parser.parse_args()
    if not all(re.fullmatch("[A-Za-z0-9_]{1,32}", name) for name in (args.run, args.rehearsal)):
        parser.error("Use distinct simple run labels")
    args.game_exe = args.game_exe.resolve(strict=True)
    source = NETWORK / args.rehearsal
    require(source.resolve(strict=True) == source, "Refuse redirected evidence directory")
    report = json.loads((source / "camp-restore.json").read_bytes())
    require(report["passed"] and report["run"] == args.rehearsal and report["executable"] == str(args.game_exe),
            "Use the executable from the successful rehearsal")
    folder = NETWORK / args.run
    folder.mkdir()
    trial = CampSnapshotRun(folder, args)
    try:
        verify(trial, source, report)
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        trial.finish("camp-restore-readback.json")
    print(f"Cold readback passed in {folder}")


if __name__ == "__main__":
    main()
