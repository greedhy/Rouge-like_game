import tempfile
import unittest
from pathlib import Path

from performance_trace import normalize_trace


class PerformanceTraceTests(unittest.TestCase):
    def test_preserves_ue_frame_columns_and_skips_footer(self):
        with tempfile.TemporaryDirectory() as folder:
            raw = Path(folder) / "raw.csv"
            target = Path(folder) / "frames.csv"
            raw.write_text(
                "EVENTS,FrameTime,GameThreadTime,GPUTime,PhysicalUsedMB\n"
                ",30000,4,6,1034\n,30000,5,7,1024,0.25\n"
                "EVENTS,FrameTime,GameThreadTime,GPUTime,PhysicalUsedMB,Streaming/NewScope\n"
                "[HasHeaderRowAtEnd],1,[config],Development\n", encoding="utf-8")
            summary = normalize_trace(raw, target)
            self.assertEqual(summary["frame_count"], 2)
            self.assertEqual(summary["gpu_p95_ms"], 7)
            self.assertEqual(summary["peak_mib"], 1034)
            self.assertIn("frame_ms,game_ms,gpu_ms,rss_mib", target.read_text(encoding="utf-8"))

    def test_rejects_missing_gpu_and_insufficient_measured_time(self):
        with tempfile.TemporaryDirectory() as folder:
            raw = Path(folder) / "raw.csv"
            target = Path(folder) / "frames.csv"
            header = "FrameTime,GameThreadTime,GPUTime,PhysicalUsedMB\n"
            for rows in ("30000,4,0,1034\n30000,4,0,1034\n", "30,4,7,1034\n30,4,7,1034\n"):
                raw.write_text(header + rows + "[platform],Windows\n", encoding="utf-8")
                with self.assertRaises(ValueError):
                    normalize_trace(raw, target)
                self.assertFalse(target.exists())


if __name__ == "__main__":
    unittest.main()
