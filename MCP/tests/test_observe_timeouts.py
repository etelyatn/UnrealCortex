"""A command sent with `observe` answers after its settle or wait, so its receive window grows."""

import pytest

from cortex_mcp.timeouts import dispatch_timeout


@pytest.mark.parametrize(
    "params, budget",
    [
        ({"observe": {}}, 0.3),
        ({"observe": {"settle": 4}}, 4),
        ({"observe": {"wait": {"type": "delay"}}}, 5),
        ({"observe": {"wait": {"type": "log_contains", "text": "x", "timeout": 120}}}, 120),
    ],
)
def test_observed_command_outlasts_its_settle_or_wait(params, budget):
    # 60 s for the action itself plus a 30 s margin, as for run_steps.
    assert dispatch_timeout("umg.act", params) == pytest.approx(90 + budget)


def test_command_without_observe_keeps_the_default_window():
    assert dispatch_timeout("umg.act", {"action": "click"}) is None


@pytest.mark.parametrize(
    "command, params, press",
    [
        ("editor.inject_key", {}, 0.1),
        ("editor.inject_key", {"action": "tap", "duration_ms": 30000}, 30),
        ("editor.inject_key", {"action": "press", "duration_ms": 30000}, 0),
        ("qa.interact", {"duration_ms": 30000}, 0),
    ],
)
def test_observed_tap_adds_the_time_until_its_release(command, params, press):
    assert dispatch_timeout(command, {**params, "observe": {}}) == pytest.approx(90.3 + press)
