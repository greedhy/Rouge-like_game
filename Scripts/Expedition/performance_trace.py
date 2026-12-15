"""Convert an Unreal CSV profiler capture to the expedition audit format."""

import csv
import math
from pathlib import Path


UE_COLUMNS = ("FrameTime", "GameThreadTime", "GPUTime", "PhysicalUsedMB")
AUDIT_COLUMNS = ("frame_ms", "game_ms", "gpu_ms", "rss_mib")


def configure_capture(probe):
    settings = probe.command("perf_configure")["perf_settings"]
    expected = {"width": 1920, "height": 1080, "quality": 2, "resolution_scale": 100, "fps_cap": 0, "vsync": False}
    if settings != expected:
        raise RuntimeError(f"Unexpected effective sampling settings: {settings}")
    return settings


def read_capture(probe, observation):
    if observation.get("perf_error"):
        raise RuntimeError(observation["perf_error"])
    raw = Path(observation["perf_csv"]).resolve()
    if raw != probe.folder / f"{probe.role}-raw.csv":
        raise RuntimeError(f"Unexpected profiler output path: {raw}")
    normalized = probe.folder / f"{probe.role}-frames.csv"
    return {"raw": raw.name, "csv": normalized.name, **normalize_trace(raw, normalized)}


def normalize_trace(source, destination):
    """Retain each measured frame and reject a missing timing channel or short capture."""
    with source.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.reader(stream)
        header = next(reader, [])
        if not all(column in header for column in UE_COLUMNS):
            raise ValueError(f"CSV profiler columns are missing in {source}")
        indices = [header.index(column) for column in UE_COLUMNS]
        samples = []
        for row in reader:
            # UE can append new stat columns as they are first sampled. Original indices stay stable.
            if row[:len(header)] == header or (row and row[0].startswith("[HasHeaderRowAtEnd]")):
                break
            if row and row[0].startswith("[platform]"):
                break
            if len(row) < len(header):
                raise ValueError(f"Unexpected row size in {source} at line {reader.line_num}")
            samples.append(tuple(float(row[index]) for index in indices))

    summary = summarize_samples(samples, source)
    with destination.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(AUDIT_COLUMNS)
        writer.writerows(samples)
    return summary


def summarize_samples(samples, source):
    """Validate whole-frame measurements and calculate the release budget metrics."""
    for index, sample in enumerate(samples, 1):
        if not all(math.isfinite(value) and value >= 0 for value in sample) or sample[0] <= 0 or sample[3] <= 0:
            raise ValueError(f"Invalid measurement in {source} at sample {index}")
    frame_ms, game_ms, gpu_ms, rss_mib = zip(*samples) if samples else ((), (), (), ())
    duration_ms = math.fsum(frame_ms)
    if len(frame_ms) < 2 or duration_ms < 60000:
        raise ValueError(f"{source} measured only {duration_ms / 1000:.2f} seconds")
    if max(game_ms) <= 0 or max(gpu_ms) <= 0:
        raise ValueError(f"{source} contains no usable game-thread or GPU timings")

    def percentile(values, fraction):
        return sorted(values)[math.ceil(len(values) * fraction) - 1]

    slow_frames = sorted(frame_ms, reverse=True)[:math.ceil(len(frame_ms) * .01)]
    return {
        "duration_seconds": duration_ms / 1000,
        "frame_count": len(samples),
        "p95_ms": percentile(frame_ms, .95),
        "p99_ms": percentile(frame_ms, .99),
        "game_p95_ms": percentile(game_ms, .95),
        "gpu_p95_ms": percentile(gpu_ms, .95),
        "one_percent_low_fps": 1000 * len(slow_frames) / math.fsum(slow_frames),
        "peak_mib": max(rss_mib),
    }
