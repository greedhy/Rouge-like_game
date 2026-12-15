"""Record the local Win64 release inputs under Saved/ExpeditionValidation (without uploading assets)."""

import argparse
import hashlib
import json
import os
import re
import subprocess
from datetime import datetime, timezone
from pathlib import Path


def collect_manifest(root):
    """Hash source, settings, project content and bundled plugin inputs in stable path order."""
    files = [root / "test_25d.uproject"]
    for name in ("Source", "Config", "Content", "Plugins"):
        for directory, children, names in os.walk(root / name, onerror=raise_walk_error):
            children[:] = [
                child for child in children
                if not child.startswith(".")
                and child not in ("Binaries", "Intermediate", "Saved", "DerivedDataCache", "__pycache__")
            ]
            files.extend(Path(directory) / filename for filename in names if not filename.startswith("."))
    rows = []
    for path in sorted(files, key=lambda entry: entry.relative_to(root).as_posix()):
        before = path.stat()
        with path.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
        after = path.stat()
        if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
            raise RuntimeError(f"Input changed while hashing: {path}")
        rows.append({"path": path.relative_to(root).as_posix(), "bytes": after.st_size, "sha256": digest})
    return rows


def raise_walk_error(error):
    raise error


def git(root, *arguments):
    return subprocess.run(["git", *arguments], cwd=root, check=True, capture_output=True).stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("label", help="New evidence directory name, for example T01-baseline")
    parser.add_argument("--engine", type=Path, default=Path("C:/Program Files/Epic Games/UE_5.8"))
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}", args.label):
        parser.error("label must be 1-64 letters, digits, underscores or hyphens")
    root = Path(__file__).resolve().parents[2]
    target = root / "Saved/ExpeditionValidation" / args.label
    target.mkdir(parents=True, exist_ok=False)
    inputs = ["Source", "Config", "Content", "Plugins", "test_25d.uproject"]
    head = git(root, "rev-parse", "HEAD").decode().strip()
    status = git(root, "-c", "core.quotepath=false", "status", "--porcelain=v1", "-uall", "--", *inputs)
    records = collect_manifest(root)
    if head != git(root, "rev-parse", "HEAD").decode().strip() or status != git(
        root, "-c", "core.quotepath=false", "status", "--porcelain=v1", "-uall", "--", *inputs
    ):
        raise RuntimeError("Source checkout or worktree status changed while recording the baseline; use a new label")
    manifest = target / "inputs.jsonl"
    with manifest.open("wb") as stream:
        for record in records:
            stream.write((json.dumps(record, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8"))
    (target / "git-status.txt").write_bytes(status)
    with manifest.open("rb") as stream:
        manifest_hash = hashlib.file_digest(stream, "sha256").hexdigest()
    summary = {
        "captured_utc": datetime.now(timezone.utc).isoformat(),
        "git_branch": git(root, "branch", "--show-current").decode().strip(),
        "git_head": head,
        "engine": json.loads((args.engine / "Engine/Build/Build.version").read_text(encoding="utf-8-sig")),
        "unlua_version": json.loads((root / "Plugins/UnLua/UnLua.uplugin").read_text(encoding="utf-8-sig"))["VersionName"],
        "file_count": len(records),
        "input_bytes": sum(item["bytes"] for item in records),
        "manifest_sha256": manifest_hash,
    }
    (target / "baseline.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(target, manifest_hash, len(records), "inputs")


if __name__ == "__main__":
    main()
