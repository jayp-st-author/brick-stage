"""Sanity-check a single-process BrickStage log after exercising menus and a gig."""
from pathlib import Path
import re
import statistics
import sys

log = Path(sys.argv[1]).read_text(encoding="utf-8")
assert "Stage GLES " in log and "AAudio 48k" in log, "Missing output initialization"
assert not re.search("Unmapped |Playback failed|Cannot load|GLES shader |FATAL EXCEPTION", log)
stats = re.findall(r"audio frames (\d+) queued (\d+) target (\d+) prime (\d+) starved (\d+) "
                   r"missing (\d+) overflow (\d+) xruns (-?\d+) peak (\d+)/(\d+) ADX mono (\d+) stereo (\d+)", log)
assert len(stats) >= 2, "Run through a song before checking"
data = [list(map(int, row)) for row in stats]
for n, (frames, queue, target, prime, gaps, missing, overflow, xruns, left, right, mono, stereo) in enumerate(data):
    assert queue <= target < 8192 and overflow == 0
    if n:
        # 263 scanlines x 2130 system ticks per DS frame.
        expected = 300 * 263 * 2130 * 48000 / 33513982
        assert abs(frames-data[n-1][0]-expected) < 2, "Mixer drift or interrupted log"
gl = re.findall(r"GLES scenes (\d+) triangles (\d+) captures (\d+) error (\w+)", log)
assert len(gl) == len(data), "Incomplete paired audio and GL reports"
assert int(gl[-1][1]) > 0 and int(gl[-1][2]) > 0
assert all(row[3] == "0" for row in gl)
assert any(row[11] > 0 and row[8] and row[9] for row in data), "No stereo stream"
streak = longest = 0
for i in range(1, len(data)):
    playing = (data[i][10] > data[i-1][10] and min(data[i][8:10]) > 0
               and int(gl[i][1]) > int(gl[i-1][1]) and int(gl[i][2]) > int(gl[i-1][2]))
    streak = streak+1 if playing else 0
    longest = max(longest, streak)
assert longest >= 4, "No sustained mono decoding with stereo mix and new stage geometry"
periods = [int(t) for t in re.findall(r"300 frames in (\d+) ms", log)]
assert periods
print(len(periods), "300-frame intervals, median", statistics.median(periods), "ms, max", max(periods), "ms")
print("Generated", data[-1][0], "stereo frames,", gl[-1][1], "triangles.",
      "Longest active interval", longest*300, "game frames")
events = sorted(map(int,re.findall(r"Event to pad poll (\d+) ms",log)))
if events:
    print(f"{len(events)} input polls across the process, median {statistics.median(events)} ms, "
          f"p95 {events[(95*len(events)-1)//100]} ms, maximum {events[-1]} ms")
print("Last sampled mono ADX block count",data[-1][10])
warning = False
for i, session in enumerate(log.split("AAudio 48k")[1:], 1):
    counters = re.findall(r"prime (\d+) starved (\d+) missing (\d+) overflow (\d+) xruns (-?\d+)",session)
    if counters:
        prime, gaps, missing, overflow, xruns = map(int,counters[-1])
        warning |= any((prime, gaps, missing, overflow, xruns))
        print(f"Session {i} last report, prime {prime}, callback gaps {gaps}, missing {missing} samples "
              f"({missing/48:.1f} ms), overflow {overflow}, device xruns {xruns}")
if warning:
    print("WARNING: audio discontinuities or unavailable device metrics. Check output on hardware.")
print("Mixer rate and sustained decoding verified. Input latency and sound quality require device testing.")
