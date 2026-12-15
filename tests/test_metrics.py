"""Small, real checks of the host-side metric math in tools/import_runs.py."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import import_runs as ir  # noqa: E402

P = 10_000_000  # 10 ms period and deadline


def cyc(idx, release, start, end, missed=0):
    lateness = end - (release + P)
    return {"cycle_idx": idx, "release_ns": release, "start_ns": start, "end_ns": end, "jitter_ns": start - release,
            "lateness_ns": lateness, "deadline_miss": lateness > 0, "missed_releases": missed,
            "robot_x_m": 0.0, "robot_v_mps": 0.0, "brake": False}


def test_percentile_nearest_rank():
    v = list(range(1, 101))  # 1..100
    assert ir.percentile(v, 50) == 50
    assert ir.percentile(v, 99) == 99
    assert ir.percentile(v, 100) == 100
    assert ir.percentile([7], 99) == 7
    assert ir.percentile([5, 1, 3], 50) == 3  # unsorted input
    with pytest.raises(ValueError):
        ir.percentile([], 50)


def test_skipped_releases_count_as_misses():
    # release 0 ok; releases at 10 and 20 ms get no execution; the cycle at 30 ms runs late by 2 ms.
    cycles = [cyc(0, 0, 100_000, 1_100_000), cyc(3, 3 * P, 3 * P + 500_000, 4 * P + 2_000_000, missed=2)]
    m = ir.controller_metrics(cycles, P, P, -1, -1)
    assert m["executions"] == 2
    assert m["missed_releases"] == 2
    assert m["late_executions"] == 1
    assert m["releases"] == 4
    assert m["misses"] == 3
    assert m["miss_rate"] == 0.75
    assert m["max_consecutive_misses"] == 3
    assert m["worst_lateness_ns"] == 2_000_000


def test_jitter_sign_convention():
    # jitter = actual_start - scheduled_release, so a late start is positive.
    m = ir.controller_metrics([cyc(0, 0, 250_000, 1_250_000)], P, P, -1, -1)
    assert m["jitter_ns"]["min"] == 250_000
    bad = cyc(0, 0, 250_000, 1_250_000)
    bad["jitter_ns"] = -250_000
    with pytest.raises(ir.SchemaError):
        ir.controller_metrics([bad], P, P, -1, -1)


def test_pre_post_split_uses_deadline():
    # The release at the injection instant has its deadline after injection, so it is post-injection.
    inj = 3 * P
    cycles = [cyc(i, i * P, i * P, i * P + 1_000_000) for i in range(6)]
    m = ir.controller_metrics(cycles, P, P, inj, -1)
    assert m["pre_injection"]["releases"] == 3
    assert m["post_injection"]["releases"] == 3


def test_miss_flag_must_match_lateness():
    c = cyc(0, 0, 0, 1_000_000)
    c["deadline_miss"] = True
    with pytest.raises(ir.SchemaError):
        ir.controller_metrics([c], P, P, -1, -1)
