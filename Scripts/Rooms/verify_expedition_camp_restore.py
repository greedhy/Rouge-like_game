"""Restart the Development game after every camp restore step using only the P0 snapshot fixtures."""

import argparse
import base64
import hashlib
import json
import re
import shutil
import subprocess
from dataclasses import dataclass
from pathlib import Path
from uuid import uuid4

from verify_expedition_recovery import require
from verify_expedition_resume import EDITOR, ROOT


NETWORK = ROOT / "Saved/Rooms/Network"
FIXTURES = {
    "solo": ("P0_SnapshotSolo01", "host", "Mage_settled", "Mage_traded"),
    "host": ("P0_SnapshotLan01", "host", "Mage_new", "Mage_settled"),
    "guest": ("P0_SnapshotLan01", "guest", "Stander_new", "Stander_settled"),
}
CASES = (*FIXTURES, "foreign", "stale", "lost_receipt", "missing_key", "duplicate", "external_change",
         "active_ticket", "conflicting_journal")
ORDER = ("LegacyClaim", "HostJournal", "Camp", "Ticket", "Profile")


def stamps(directory):
    """Keep hashes in memory only. Never emit credential or journal contents in the test report."""
    if not directory.exists():
        return {}
    require(directory.resolve(strict=True) == directory, "Refuse a redirected evidence directory")
    result = {}
    for path in directory.iterdir():
        require(path.resolve(strict=True) == path and path.is_file(), "Unexpected directory or redirected file")
        stat = path.stat()
        result[path.name] = (stat.st_size, stat.st_mtime_ns, hashlib.sha256(path.read_bytes()).digest())
    return result


@dataclass
class Snapshot:
    raw: bytes
    files: dict
    generation: int

    @classmethod
    def read(cls, path, manifest):
        """Both archives must match the evidence produced by the original game run."""
        raw = path.read_bytes()
        require(hashlib.sha256(raw).hexdigest() == manifest["sha256"], f"Changed fixture: {path.name}")
        data = json.loads(raw)["Data"]
        files = {row["Role"]: base64.b64decode(row["Bytes"], validate=True)
                 for row in data["Files"] if row["bPresent"]}
        require({role: len(data) for role, data in files.items()} == manifest["file_sizes"]
                and files.keys() <= set(ORDER), "Unexpected fixture components")
        return cls(raw, files, manifest["generation"])


class Fixture:
    def __init__(self, label):
        run, user, earlier, latest = FIXTURES[label]
        source = NETWORK / run
        report = source / "camp-snapshot.json"
        require(report.resolve(strict=True) == report, "Refuse a redirected fixture report")
        evidence = json.loads(report.read_bytes())
        require(evidence["passed"] and evidence["run"] == run, f"Unverified snapshot fixture: {run}")
        before, after = (evidence["checks"][k]["manifest"] for k in (earlier, latest))
        self.character = after["character"]
        require(re.fullmatch("[A-F0-9]{32}", self.character) and self.character == before["character"],
                "Invalid or mixed fixture character")
        self.directory = source / f"User-{user}/Saved/SaveGames"
        self.original = stamps(self.directory)
        self.key = self.directory / f"ExpeditionCharacterKey_{self.character}.sav"
        require(self.original[self.key.name][0] == 32, "Missing original synthetic credential")
        path = self.directory / f"CampSnapshot_{self.character}.json"
        self.before = Snapshot.read(path.with_suffix(".json.bak"), before)
        self.after = Snapshot.read(path, after)


def changed_roles(before, after):
    return [role for role in ORDER if before.get(role) != after.get(role)]


def check_result(log, expected):
    results = re.findall(r"\bCampRestoreProbe Result=(\w+)", log)
    require(results == [expected], f"Expected one {expected}, observed {results}")


def check_output(directory, expected, previous, status, changed=None):
    """Compare exact bytes and write times to catch an invisible rewrite or an extra publication."""
    current = stamps(directory)
    if status in ("Rejected", "AlreadyApplied"):
        require(current == previous, f"{status} changed the rehearsal")
        return
    seals = {"Prepared.seal"}
    if status == "Completed":
        seals.add("Completed.seal")
    require(current.keys() == expected.keys() | seals, f"Unexpected output after {status}: {list(current)}")
    for name in seals:
        require(current[name][0] > 0, f"Empty {name}")
    for name, raw in expected.items():
        require((directory / name).read_bytes() == raw, f"Wrong bytes after {status}: {name}")
    for name in previous.keys() - {changed}:
        require(previous[name] == current[name], f"Rewrote unchanged {name} after {status}")


class RestoreRun:
    def __init__(self, args, folder):
        self.args = args
        self.folder = folder
        self.report = {"run": args.run, "executable": str(args.game_exe or EDITOR),
                       "passed": False, "processes": {}, "checks": {}}

    def launch(self, label, user, character, status):
        log = self.folder / f"{label}.log"
        prefix = [str(self.args.game_exe)] if self.args.game_exe else [str(EDITOR), str(ROOT / "test_25d.uproject"), "-game"]
        options = ["/Game/levels/LoadMenu", "-unattended", "-nosplash", "-nullrhi", "-nosound", "-NoLiveCoding",
                   "-DisablePlugins=SOMOLMCP", "-SaveToUserDir", f"-UserDir={user}", f"-abslog={log}",
                   "-CampRestoreProbe", f"-RestoreCharacter={character}", "-ExecCmds=CampRestoreStep,Quit"]
        record = self.report["processes"][label] = {"expected": status, "log": log.name}
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        result = subprocess.run(prefix + options, cwd=self.folder, timeout=self.args.timeout, startupinfo=startup)
        record["exit_code"] = result.returncode
        require(result.returncode == 0, f"{label} failed with exit code {result.returncode}")
        check_result(log.read_text(encoding="utf-8-sig", errors="replace"), status)
        record["result"] = status

    def exercise(self, case):
        """Populate only a fresh user's inputs. Each game invocation must leave its SaveGames untouched."""
        actor = {"foreign": "host", "stale": "solo", "lost_receipt": "guest", "missing_key": "host",
                 "duplicate": "guest", "external_change": "host", "active_ticket": "guest",
                 "conflicting_journal": "host"}.get(case, case)
        source = Fixture(actor)
        before, after = source.before, source.after
        if case == "foreign":
            after = Fixture("guest").after
        if case in ("stale", "lost_receipt"):
            before, after = after, before

        operation = uuid4().hex.upper()
        user = self.folder / ("CampRestoreQA_" + operation)
        user.mkdir()
        inputs = user / "Saved/RestoreInput"
        saves = user / "Saved/SaveGames"
        output = user / "Saved/CampRestoreRehearsals" / operation
        inputs.mkdir(parents=True)
        saves.mkdir()
        (inputs / "Before.json").write_bytes(before.raw)
        (inputs / "After.json").write_bytes(after.raw)
        if case != "missing_key":
            shutil.copyfile(source.key, saves / source.key.name)
        if case == "duplicate":
            (saves / "LoadSlot_1.json").write_bytes(before.files["Profile"])
        if case in ("active_ticket", "conflicting_journal"):
            # A previous ticket or a different host ACK set must never be silently ignored.
            prefix = "ExpeditionTicket_" if case == "active_ticket" else "ExpeditionRun_"
            backup, = source.directory.glob(prefix + "*.json.bak")
            raw = backup.read_bytes()
            record = json.loads(raw)["Data"]
            if case == "active_ticket":
                require(not record["bClosed"], "Expected the original open ticket")
            else:
                require(any(not member["bAcknowledged"] for member in record["Members"]),
                        "Expected different acknowledgements")
            (saves / backup.stem).write_bytes(raw)
        protected = stamps(saves), stamps(inputs)
        evidence = self.report["checks"][case] = {
            "operation": operation, "actor": actor, "generations": [before.generation, after.generation],
            "steps": [], "passed": False,
        }
        expected = {"Before.json": before.raw, "After.json": after.raw}
        expected.update({role + ".bytes": raw for role, raw in before.files.items()})

        def step(status, changed=None):
            previous = stamps(output)
            label = f"{case}_{len(evidence['steps']):02}"
            try:
                self.launch(label, user, source.character, status)
            finally:
                require((stamps(saves), stamps(inputs)) == protected and stamps(source.directory) == source.original,
                        f"{label} changed a protected file")
            check_output(output, expected, previous, status, changed)
            evidence["steps"].append(changed or status)
            print(f"{label}: {status} {changed or ''}", flush=True)

        if case not in FIXTURES and case != "external_change":
            step("Rejected")
        else:
            step("Prepared")
            for role in changed_roles(before.files, after.files):
                name = role + ".bytes"
                expected[name] = after.files[role]
                step("Advanced", name)
                if case == "external_change":
                    # Replace a pending component with a valid profile from a different synthetic character.
                    profile = output / "Profile.bytes"
                    require(profile.resolve(strict=True) == profile and profile.stat().st_nlink == 1,
                            "Refuse to alter a redirected or linked file")
                    profile.write_bytes(Fixture("guest").before.files["Profile"])
                    step("Rejected")
                    break
            else:
                step("Completed")
                step("AlreadyApplied")
        evidence["passed"] = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--game-exe", type=Path, help="Win64 Development executable, otherwise Editor -game")
    parser.add_argument("--timeout", type=int, default=100, help="Timeout per game process in seconds")
    parser.add_argument("--case", choices=CASES, action="append", help="Repeat to select cases. Defaults to all.")
    args = parser.parse_args()
    if not re.fullmatch("[A-Za-z0-9_]{1,32}", args.run) or args.timeout <= 0:
        parser.error("Choose a short new run name and a positive timeout")
    if args.game_exe:
        args.game_exe = args.game_exe.resolve(strict=True)
    require(NETWORK.resolve(strict=True) == NETWORK, "Refuse a redirected network fixture directory")
    folder = NETWORK / args.run
    folder.mkdir()
    trial = RestoreRun(args, folder)
    try:
        for case in dict.fromkeys(args.case or CASES):
            trial.exercise(case)
        trial.report["passed"] = True
    except Exception as error:
        trial.report["error"] = str(error)
        raise
    finally:
        (folder / "camp-restore.json").write_text(json.dumps(trial.report, indent=2), encoding="utf-8")
    print(f"Camp restore rehearsal passed in {folder}")


if __name__ == "__main__":
    main()
