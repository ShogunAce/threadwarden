"""Schema validation and run separation in tools/import_runs.py."""
import json
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import import_runs as ir  # noqa: E402


def ev(event, run_id="r1", mode="baseline", **kw):
    e = {"schema_version": 1, "run_id": run_id, "mode": mode, "target": "t", "t_ns": 0, "event": event}
    e.update(kw)
    return json.dumps(e)


STARTED = dict(target_info={}, config={})


def test_valid_line_passes():
    assert ir.validate_line(ev("bug_injected"))["event"] == "bug_injected"


@pytest.mark.parametrize("line", [
    "not json",
    "[1, 2]",
    json.dumps({"schema_version": 1, "run_id": "r", "mode": "baseline", "target": "t", "t_ns": 0}),  # no event
    ev("bug_injected").replace('"schema_version": 1', '"schema_version": 2'),
    ev("bug_injected", mode="turbo"),
    ev("teleport"),
    ev("bug_injected").replace('"t_ns": 0', '"t_ns": "0"'),
    ev("perception_burst", release_ns=0, end_ns=5),  # missing latency_ns
    ev("run_completed", complete="yes", summary={}),  # wrong type
])
def test_malformed_lines_rejected(line):
    with pytest.raises(ir.SchemaError):
        ir.validate_line(line)


def test_run_separation():
    good = "\n".join([ev("run_started", **STARTED), ev("bug_injected")])
    assert len(ir.parse_run(good)) == 2
    mixed = "\n".join([ev("run_started", **STARTED), ev("bug_injected", run_id="r2")])
    with pytest.raises(ir.SchemaError, match="mixes runs"):
        ir.parse_run(mixed)
    mixed_mode = "\n".join([ev("run_started", **STARTED), ev("bug_injected", mode="warden")])
    with pytest.raises(ir.SchemaError, match="mixes runs"):
        ir.parse_run(mixed_mode)


def test_first_event_must_be_run_started():
    with pytest.raises(ir.SchemaError):
        ir.parse_run(ev("bug_injected"))
