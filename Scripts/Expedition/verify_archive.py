"""Check an extracted Win64 game against its build machine's manifest. No UE install or project is required."""

import argparse
import hashlib
import json
from pathlib import Path


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify_archive(archive, index, expected_sha256):
    """Verify a known manifest before reading its relative paths. Never launch the executable or write to the copy."""
    if digest(index) != expected_sha256:
        raise ValueError("Archive manifest does not match the expected SHA-256")
    rows = json.loads(index.read_text(encoding="utf-8-sig"))
    if not isinstance(rows, list) or not all(isinstance(row, dict) and isinstance(row.get("path"), str)
                                             and isinstance(row.get("sha256"), str) for row in rows):
        raise ValueError("Invalid archive file list")
    root = archive.resolve(strict=True)
    files = {p.relative_to(root).as_posix(): p for p in root.rglob("*") if p.is_file()}
    if "test_25d.exe" not in files or len(rows) != len(files) or {row["path"] for row in rows} != files.keys():
        raise ValueError("Archive file set changed or game executable missing")
    for row in rows:
        path = files[row["path"]]
        if path.resolve() != path or path.stat().st_size == 0 or digest(path) != row["sha256"]:
            raise ValueError(f"Archive file changed or misplaced: {row['path']}")
    return len(files)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="Extracted Windows folder")
    parser.add_argument("index", type=Path, help="archive-files.json outside that folder")
    parser.add_argument("expected_sha256", help="archive_sha256 from the source machine's receipt")
    args = parser.parse_args()
    try:
        count = verify_archive(args.archive, args.index, args.expected_sha256)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(json.dumps({"files": count, "archive_sha256": args.expected_sha256, "passed": True}))
