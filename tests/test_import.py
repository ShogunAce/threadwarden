"""A damaged or altered run must be flagged and never averaged in (tools/import_runs.py).

Each test alters an in-memory copy of a real recorded run, written to a temporary directory only.
"""
import json
import sys
import tempfile
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import import_runs as ir  # noqa: E402

REAL = sorted((ROOT / "data" / "runs").glob("*_warden_r1.jsonl"))[0]


@pytest.fixture
def tmp_path():
    # Private directory: pytest's shared temp root can be locked by another account on Windows.
    with tempfile.TemporaryDirectory() as d:
        yield Path(d)


@pytest.fixture
def lines():
    return REAL.read_text().splitlines()


def load(tmp_path, lines):
    p = tmp_path / "run.jsonl"
    p.write_text("\n".join(lines) + "\n")
    return ir.import_file(p)


def edit_first(lines, event, fn):
    for i, l in enumerate(lines):
        e = json.loads(l)
        if e["event"] == event:
            fn(e)
            lines[i] = json.dumps(e)
            return
    raise AssertionError(event)


def test_untouched_run_verifies(tmp_path, lines):
    assert load(tmp_path, lines)["verified"]


def test_altered_summary_is_a_mismatch(tmp_path, lines):
    edit_first(lines, "run_completed", lambda e: e["summary"]["controller"].update(misses=0))
    rec = load(tmp_path, lines)
    assert rec["status"] == "mismatch" and not rec["verified"]


def test_deleted_cycle_is_a_mismatch(tmp_path, lines):
    i = next(i for i, l in enumerate(lines) if json.loads(l)["event"] == "cycle")
    del lines[i]
    assert load(tmp_path, lines)["status"] == "mismatch"


def test_run_without_summary_is_incomplete(tmp_path, lines):
    assert load(tmp_path, lines[:-1])["status"] == "incomplete"


def test_log_overflow_is_incomplete(tmp_path, lines):
    edit_first(lines, "run_completed", lambda e: e.update(logs_overflow=True))
    assert load(tmp_path, lines)["status"] == "incomplete"


def test_half_written_line_is_invalid(tmp_path, lines):
    lines[-1] = lines[-1][:40]
    assert load(tmp_path, lines)["status"] == "invalid"


def test_missing_config_field_is_invalid(tmp_path, lines):
    edit_first(lines, "run_started", lambda e: e["config"].pop("period_ns"))
    assert load(tmp_path, lines)["status"] == "invalid"


def test_unverified_runs_are_never_averaged(tmp_path, lines):
    good = load(tmp_path, list(lines))
    edit_first(lines, "run_completed", lambda e: e["summary"]["controller"].update(misses=0))
    bad = load(tmp_path, lines)
    agg = ir.aggregate([good, bad])["warden"]
    assert agg["n"] == 1 and len(agg["excluded_runs"]) == 1
