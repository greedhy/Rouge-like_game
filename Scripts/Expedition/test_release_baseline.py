import tempfile
import unittest
from pathlib import Path

import release_baseline


class ReleaseBaselineTests(unittest.TestCase):
    def test_manifest_detects_same_size_asset_edits_and_excludes_build_products(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            asset = root / "Content/Room.umap"
            for relative in (
                "test_25d.uproject", "Config/DefaultGame.ini", "Source/Gameplay.cpp", "Content/Room.umap",
                "Plugins/UnLua/UnLua.uplugin", "Plugins/UnLua/Content/Script/boot.lua",
                "Plugins/UnLua/Binaries/Win64/out.dll", "Plugins/UnLua/Intermediate/Temp.cpp",
                "Saved/SaveGames/Private.sav",
            ):
                path = root / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"first")
            before = release_baseline.collect_manifest(root)
            self.assertEqual([row["path"] for row in before], [
                "Config/DefaultGame.ini", "Content/Room.umap", "Plugins/UnLua/Content/Script/boot.lua",
                "Plugins/UnLua/UnLua.uplugin", "Source/Gameplay.cpp", "test_25d.uproject",
            ])
            asset.write_bytes(b"other")
            after = release_baseline.collect_manifest(root)
            changes = [a["path"] for a, b in zip(before, after) if a["sha256"] != b["sha256"]]
            self.assertEqual(changes, ["Content/Room.umap"])


if __name__ == "__main__":
    unittest.main()
