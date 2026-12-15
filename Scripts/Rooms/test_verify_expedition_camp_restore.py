"""Fast checks for the restore driver's evidence rules, without starting Unreal or opening any save."""

import tempfile
import unittest
from pathlib import Path

from verify_expedition_camp_restore import changed_roles, check_output, check_result, stamps


class CampRestoreEvidenceTests(unittest.TestCase):
    def test_role_order_and_noop(self):
        before = {"Profile": b"old", "Camp": b"same"}
        after = {"Profile": b"new", "Camp": b"same", "HostJournal": b"run", "Ticket": b"done"}
        self.assertEqual(changed_roles(before, after), ["HostJournal", "Ticket", "Profile"])
        self.assertEqual(changed_roles(after, after), [])

    def test_must_have_exactly_one_result(self):
        line = "LogTemp: Display: CampRestoreProbe Result=Advanced\n"
        check_result(line, "Advanced")
        for text in ("", line * 2, line.replace("Advanced", "Rejected")):
            with self.assertRaises(AssertionError):
                check_result(text, "Advanced")

    def test_hidden_write_or_mixed_result_is_a_failure(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / "Prepared.seal").write_bytes(b"ok")
            (path / "Before.json").write_bytes(b"original")
            (path / "After.json").write_bytes(b"candidate")
            profile = path / "Profile.bytes"
            profile.write_bytes(b"old")
            original = stamps(path)
            profile.write_bytes(b"new")
            expected = {"Before.json": b"original", "After.json": b"candidate", "Profile.bytes": b"new"}
            check_output(path, expected, original, "Advanced", "Profile.bytes")
            with self.assertRaises(AssertionError):
                check_output(path, expected, original, "Rejected")
            (path / "Completed.seal").write_bytes(b"premature")
            with self.assertRaises(AssertionError):
                check_output(path, expected, original, "Advanced", "Profile.bytes")


if __name__ == "__main__":
    unittest.main()
