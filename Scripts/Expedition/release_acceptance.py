"""Create and inspect local expedition release evidence. All execution stages require an explicit subcommand."""

import argparse
import csv
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

import release_baseline
from performance_trace import AUDIT_COLUMNS, summarize_samples
from verify_archive import verify_archive

ROOT = Path(__file__).resolve().parents[2]
EVIDENCE = ROOT / "Saved/ExpeditionValidation"
DEFAULT_ENGINE = Path("C:/Program Files/Epic Games/UE_5.8")
DOMAINS = ("Expedition", "Rooms", "DungeonGeneration", "Roguelike", "Inventory", "Equipment", "Loot",
           "UnifiedGA", "AbilityTimeline", "Stander", "StanderCombo", "StanderWeapons")
ANCHORS = {
    "test_25d.Expedition.Entry.SoloTravel",
    "test_25d.Expedition.Profile.LegacyIdentityCommit",
    "test_25d.DungeonGeneration.ReadinessBarrier",
    "test_25d.Roguelike.Economy.ChestPendingAndIdentity",
    "test_25d.Inventory.BackpackSnapshotRoundTripsStableSlots",
    "test_25d.Loot.SharedRules",
    "test_25d.UnifiedGA.Catalog.AllConfigurationAssets",
    "test_25d.AbilityTimeline.RealMontageNotifyAndCleanup",
    "test_25d.Stander.AuthoredAssets",
}
# Each row is a separately witnessed operation; the manual includes expected observations.
GATES = {
    "dev-assets-and-migration": 1, "early-extraction": 1, "team-wipe": 2, "boss-extraction": 2,
    "safe-resume-and-descent": 2, "first-host-guest-cold-start": 2, "reversed-host-cold-start": 2,
    "loss-and-reconnect": 2, "null-id-member-recovery": 1, "full-disk-and-replayed-ack": 2, "transition-memory": 1,
    "solo-soak": 1, "lan-soak": 2, "blind-new-player": 1, "legacy-upgrade-and-rollback": 1,
    "shipping-offline-lan": 2, "release-content-rights-and-credits": 1, "user-pie": 1,
    "profession-loadouts": 2, "regional-routes": 2, "camp-resident-stations": 2, "local-controls-and-audio": 2,
    "downed-and-debrief": 2,
}
SCENES = ("empty", "normal", "peak", "mass200")
CONFIGS = ("Development", "Shipping")


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def require_frozen(candidate):
    """Recompute from the same paths and line encoding as the existing input manifest."""
    expected = read(candidate / "baseline.json")["manifest_sha256"]
    require(digest(candidate / "inputs.jsonl") == expected, "Frozen manifest file changed")
    current = hashlib.sha256()
    for row in release_baseline.collect_manifest(ROOT):
        current.update((json.dumps(row, ensure_ascii=False, separators=(",", ":")) + "\n").encode())
    require(current.hexdigest() == expected, "Source, assets, plugin or settings differ from the frozen candidate")
    return expected


def execute(arguments, directory, name, timeout, env=None):
    """Use a unique output directory. A timeout or nonzero return retains the evidence and fails the stage."""
    with (directory / (name + ".console.log")).open("wb") as console:
        subprocess.run([str(arg) for arg in arguments], cwd=ROOT, stdout=console, stderr=subprocess.STDOUT,
                       timeout=timeout, env=env, check=True)


def artifact(root, name):
    require(isinstance(name, str) and bool(name.strip()), "Missing evidence path")
    path = (root / name).resolve()
    require(path.is_relative_to(root.resolve()) and path.is_file() and path.stat().st_size > 0,
            f"Missing or misplaced evidence: {name}")
    return path


def prepare(args, candidate):
    require(not candidate.exists(), "Use a new candidate label")
    subprocess.run([sys.executable, str(ROOT / "Scripts/Expedition/release_baseline.py"), args.label,
                    "--engine", str(args.engine)], check=True)
    rows = {name: {"result": "pending", "devices": [], "seed": None, "observed": "", "facts": {}, "artifacts": []}
            for name in GATES}
    write(candidate / "manual.json", {"manifest": read(candidate / "baseline.json")["manifest_sha256"],
          "archive_sha256": {}, "warnings_reviewed": [], "cases": rows})
    write(candidate / "performance.json", {"runs": [], "recommended_device": "", "minimum_device": ""})
    (candidate / "artifacts").mkdir()


def enumerated(path, scope):
    text = path.read_text(encoding="utf-8-sig", errors="replace")
    names = set(re.findall(r"LogAutomationCommandLine:\s*(?:Display:\s*)?'(test_25d\.[^'\r\n]+)'", text))
    require(ANCHORS <= names, f"Missing mandatory tests in live UE enumeration: {sorted(ANCHORS - names)}")
    if scope == "domains":
        names = {name for name in names if any(name.startswith(f"test_25d.{domain}.") for domain in DOMAINS)}
    return names


def validate_report(directory, scope):
    expected = enumerated(directory / "enumeration.log", scope)
    report = read(directory / "report/index.json")
    rows = report.get("tests", [])
    unfinished = {field: report.get(field) for field in ("failed", "notRun", "inProcess")}
    if any(count != 0 for count in unfinished.values()):
        incomplete = [row.get("fullTestPath") for row in rows if row.get("state") != "Success"]
        raise ValueError(f"Unsuccessful UE report {directory / 'report/index.json'}: {unfinished}; {incomplete[:8]}")
    names = {row["fullTestPath"] for row in rows}
    require(len(rows) == len(names) and names == expected,
            f"UE test selection mismatch; missing {sorted(expected - names)[:8]}, extra {sorted(names - expected)[:8]}")
    require(all(row.get("state") == "Success" for row in rows), "Unsuccessful test row")
    require(report.get("succeeded", 0) + report.get("succeededWithWarnings", 0) == len(rows), "Invalid success totals")
    return {"tests": len(rows), "warnings": [row["fullTestPath"] for row in rows if row.get("warnings", 0) > 0]}


def automate(args, candidate):
    manifest = require_frozen(candidate)
    directory = candidate / ("automation-" + args.scope)
    directory.mkdir()
    project = ROOT / "test_25d.uproject"
    execute([args.engine / "Engine/Build/BatchFiles/Build.bat", "test_25dEditor", "Win64", "Development", project,
             "-WaitMutex", "-NoHotReloadFromIDE"], directory, "build", args.timeout)
    editor = args.engine / "Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
    # The test runner uses UE's automation controller and does not need the editor MCP listener.
    common = [editor, project, "-unattended", "-nop4", "-nosplash", "-DisablePlugins=SOMOLMCP", "-SaveToUserDir",
              f"-UserDir={directory / 'user'}", "-TestExit=Automation Test Queue Empty"]
    if args.rhi:
        common.append("-" + args.rhi)
    execute([*common, "-ExecCmds=Automation List", f"-abslog={directory / 'enumeration.log'}"],
            directory, "enumeration", args.timeout)
    enumerated(directory / "enumeration.log", args.scope)
    filters = "test_25d." if args.scope == "full" else "+".join("test_25d." + domain + "." for domain in DOMAINS)
    execute([*common, "-ExecCmds=Automation RunTests " + filters, f"-ReportExportPath={directory / 'report'}",
             f"-abslog={directory / 'execution.log'}"], directory, "execution", args.timeout)
    receipt = validate_report(directory, args.scope)
    env = os.environ.copy()
    lua_path = str(ROOT / "Content/Script/?.lua") + ";;"
    env.update({"LUA_PATH": lua_path, "LUA_PATH_5_4": lua_path})
    for script in ("dungeon_augments_test", "player_kill_score_test"):
        execute([args.lua, ROOT / "Scripts/Tests" / (script + ".lua")], directory, script, args.timeout, env)
    require_frozen(candidate)
    write(directory / "receipt.json", {**receipt, "manifest": manifest, "scope": args.scope,
          "rhi": args.rhi or "project-default",
          "report_sha256": digest(directory / "report/index.json"), "enumeration_sha256": digest(directory / "enumeration.log")})


def package(args, candidate):
    manifest = require_frozen(candidate)
    directory = candidate / ("package-" + args.config)
    directory.mkdir()
    sibling = args.label + ("-dev" if args.config == "Development" else "-ship")
    execute(["powershell.exe", "-NoProfile", "-File", ROOT / "Scripts/Expedition/package_development.ps1",
             "-Label", sibling, "-EngineRoot", args.engine, "-Configuration", args.config],
            directory, "package", args.timeout)
    package_root = EVIDENCE / sibling
    result = read(package_root / "package-result.json")
    require(result.get("ArchiveComplete") and result.get("UatExit") == 0 and result.get("Configuration") == args.config,
            "UAT did not produce a complete matching archive")
    archive = package_root / "Archive/Windows"
    records = [{"path": p.relative_to(archive).as_posix(), "sha256": digest(p)} for p in sorted(archive.rglob("*")) if p.is_file()]
    require(any(row["path"] == "test_25d.exe" for row in records), "Archive executable is missing")
    write(directory / "archive-files.json", records)
    require_frozen(candidate)
    write(directory / "receipt.json", {"manifest": manifest, "archive_sha256": digest(directory / "archive-files.json"),
                                      "package_label": sibling})


def inspect_performance(candidate):
    config = read(candidate / "performance.json")
    seen = set()
    sampled_files = set()
    output = []
    require(all(config.get(name) for name in ("recommended_device", "minimum_device")), "Missing hardware descriptions")
    for row in config["runs"]:
        tier, scene, repeat = row["tier"], row["scene"], row["repeat"]
        key = (tier, scene, repeat)
        require(tier in ("recommended", "minimum") and scene in SCENES and repeat in (1, 2, 3) and key not in seen,
                f"Invalid performance sample {key}")
        seen.add(key)
        path = artifact(candidate / "artifacts", row["csv"])
        require(path not in sampled_files, f"Same trace reused across performance conditions: {path}")
        sampled_files.add(path)
        with path.open(encoding="utf-8-sig", newline="") as stream:
            samples = [tuple(float(sample[field]) for field in AUDIT_COLUMNS) for sample in csv.DictReader(stream)]
        metrics = summarize_samples(samples, path)
        p95, p99 = metrics["p95_ms"], metrics["p99_ms"]
        if scene == "normal":
            require(p95 <= (16.7 if tier == "recommended" else 33.3) and (tier != "recommended" or p99 <= 25),
                    f"Normal combat frame budget missed {key}: {p95:.2f}/{p99:.2f} ms")
        output.append({"tier": tier, "scene": scene, "repeat": repeat, **metrics})
    require(len(seen) == 2 * len(SCENES) * 3, "Performance sample matrix is incomplete")
    return output


def audit(args, candidate):
    manifest = read(candidate / "baseline.json")["manifest_sha256"]
    manual = read(candidate / "manual.json")
    problems = []
    output = {}
    def check(label, action):
        try:
            output[label] = action()
        except (ValueError, KeyError, OSError, TypeError) as error:
            problems.append(f"{label}: {error}")
    def automation_stage():
        directory = candidate / "automation-full"
        receipt = read(directory / "receipt.json")
        summary = validate_report(directory, "full")
        require(receipt["manifest"] == manifest and receipt["report_sha256"] == digest(directory / "report/index.json") and
                receipt["enumeration_sha256"] == digest(directory / "enumeration.log"), "Mismatched full test receipt")
        require(set(summary["warnings"]) <= set(manual["warnings_reviewed"]), "UE warnings still await review")
        return summary
    def packages():
        # Both local copies can be checked before a second machine confirms the received digests.
        verified = {}
        for config in CONFIGS:
            directory = candidate / ("package-" + config)
            receipt = read(directory / "receipt.json")
            sha = digest(directory / "archive-files.json")
            require(receipt["manifest"] == manifest and receipt["archive_sha256"] == sha,
                    f"Unmatched {config} archive receipt")
            archive = EVIDENCE / receipt["package_label"] / "Archive/Windows"
            count = verify_archive(archive, directory / "archive-files.json", sha)
            verified[config] = {"archive_sha256": sha, "files": count}
        output["local-archives"] = verified
        for config, result in verified.items():
            observed = manual["archive_sha256"].get(config)
            require(not observed or observed == result["archive_sha256"], f"Unmatched {config} archive confirmation")
        missing = [key for key in verified if not manual["archive_sha256"].get(key)]
        require(not missing, f"Missing archive confirmation in manual.json: {', '.join(missing)}")
        return True
    def manual_case(name, devices):
        row = manual["cases"][name]
        require(manual.get("manifest") == manifest and row["result"] == "pass" and row["observed"].strip(),
                "Requires completed observations on this candidate")
        require(len({device.strip() for device in row["devices"] if device.strip()}) >= devices,
                f"Requires {devices} different device(s)")
        facts = row["facts"]
        if name in ("solo-soak", "lan-soak"):
            require(facts.get("elapsed_minutes", 0) >= 120, "Requires a two-hour session")
        if name == "transition-memory":
            require(facts.get("transitions", 0) >= 10, "Requires at least 10 measured transitions")
        if name == "loss-and-reconnect":
            require(facts.get("rtt_ms") == 80 and facts.get("loss_percent") == 1 and
                    set(facts.get("disconnect_phases", [])) == {"combat", "travel", "settlement"},
                    "Missing network fault conditions")
        if name == "null-id-member-recovery":
            require(facts.get("processes") == 2 and facts.get("null_id_changed") is True and
                    facts.get("original_member_resumed") is True and facts.get("original_member_received_once") is True and
                    facts.get("guid_only_rejected") is True and facts.get("wrong_proof_rejected") is True and
                    facts.get("interrupted_first_admission_recovered") is True,
                    "Requires same-machine restart, recovered admission and ownership checks")
        if name in ("first-host-guest-cold-start", "reversed-host-cold-start"):
            first = manual["cases"]["first-host-guest-cold-start"]["facts"]
            host, guest = facts.get("host"), facts.get("guest")
            require(host != guest and {host, guest} == set(row["devices"]), "Record actual host and guest")
            if name == "reversed-host-cold-start":
                require(host == first.get("guest") and guest == first.get("host"), "Hosts were not swapped")
            require(facts.get("guest_cold_singleplayer") is True and facts.get("host_received_guest_item") is False and
                    bool(facts.get("item_at_extraction")) and facts["item_at_extraction"] == facts.get("item_after_restart"),
                    "Guest item identity does not match the independent cold read")
        if name == "full-disk-and-replayed-ack":
            require(facts.get("delivered_copies") == 1 and facts.get("ack_replays", 0) >= 1,
                    "Record exactly one delivered item after an acknowledged retry")
        if name not in ("release-content-rights-and-credits", "user-pie"):
            require(type(row.get("seed")) is int, "A reproducible seed is required")
        require(len(row["artifacts"]) >= devices, "Missing independent artifacts")
        files = [artifact(candidate / "artifacts", path) for path in row["artifacts"]]
        require(len(set(files)) == len(files), "Duplicate evidence path")
        return {p.relative_to(candidate).as_posix(): digest(p) for p in files}
    check("frozen-inputs", lambda: require_frozen(candidate))
    check("full-automation-and-lua", automation_stage)
    check("development-and-shipping", packages)
    check("frame-times", lambda: inspect_performance(candidate))
    for name, devices in GATES.items():
        check(name, lambda n=name, d=devices: manual_case(n, d))
    print(json.dumps({"passed": not problems, "evidence": output, "open": problems}, ensure_ascii=True, indent=2))
    return int(bool(problems))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", choices=("prepare", "automation", "package", "audit"))
    parser.add_argument("label", help="New candidate identifier, at most 55 letters, digits, hyphens or underscores")
    parser.add_argument("--engine", type=Path, default=DEFAULT_ENGINE)
    parser.add_argument("--lua", default="lua", help="Lua 5.4-compatible executable")
    parser.add_argument("--scope", choices=("domains", "full"), default="domains")
    parser.add_argument("--rhi", choices=("d3d11", "d3d12", "nullrhi"), help="Override the automation renderer")
    parser.add_argument("--config", choices=CONFIGS, default="Development")
    parser.add_argument("--timeout", type=int, default=14400, help="Maximum seconds for each individual process")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,54}", args.label) or args.timeout < 1:
        parser.error("Invalid candidate label or timeout")
    candidate = EVIDENCE / args.label
    return {"prepare": prepare, "automation": automate, "package": package, "audit": audit}[args.stage](args, candidate)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as exc:
        sys.exit(str(exc))
