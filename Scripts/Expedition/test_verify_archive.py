"""The game copy on a second machine must match a known archive without extra or redirected files."""

import hashlib
import json
import tempfile
import unittest
from pathlib import Path

from verify_archive import verify_archive


class ArchiveTests(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name) / "Windows"
        self.root.mkdir()
        self.index = self.root.parent / "archive-files.json"
        self.game = self.root / "test_25d.exe"
        self.game.write_bytes(b"test-only")
        self.row = {"path": self.game.name, "sha256": hashlib.sha256(b"test-only").hexdigest()}

    def record(self, rows):
        self.index.write_text(json.dumps(rows), encoding="utf-8")
        return hashlib.sha256(self.index.read_bytes()).hexdigest()

    def test_copy_and_bad_bytes(self):
        sha = self.record([self.row])
        self.assertEqual(verify_archive(self.root, self.index, sha), 1)
        with self.assertRaises(ValueError):
            verify_archive(self.root, self.index, "0" * 64)
        self.game.write_bytes(b"mismatch")
        with self.assertRaises(ValueError):
            verify_archive(self.root, self.index, sha)

    def test_file_set_and_paths(self):
        for rows in ([], [self.row, self.row], [dict(self.row, path="../test_25d.exe")]):
            with self.assertRaises(ValueError):
                verify_archive(self.root, self.index, self.record(rows))
        sha = self.record([self.row])
        (self.root / "extra").write_bytes(b"unexpected")
        with self.assertRaises(ValueError):
            verify_archive(self.root, self.index, sha)
