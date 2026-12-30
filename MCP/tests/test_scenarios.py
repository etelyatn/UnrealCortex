"""scenario_compose: a saved (or inline) check runs as one run_steps chain and answers pass or fail."""

import json
from unittest.mock import MagicMock

import pytest
from mcp.types import CallToolResult
from PIL import Image

from cortex_mcp.tcp_client import UECommandError, UECommandNotDispatchedError
from cortex_mcp.tools.composites.scenario import register_scenario_compose_tools


class _Registrar:
    def __init__(self):
        self.tools = {}

    def tool(self, name=None, **_kwargs):
        def decorator(fn):
            self.tools[name] = fn
            return fn

        return decorator


def _passed(*commands):
    return {
        "results": [{"index": i, "command": c, "success": True, "data": {}} for i, c in enumerate(commands)],
        "count": len(commands),
        "total_steps": len(commands),
        "succeeded": True,
        "timed_out": False,
        "total_timing_ms": 1234.4,
    }


def _failed_at(index, total, **entry):
    results = [{"index": i, "command": "t.ok", "success": True, "data": {}} for i in range(index)]
    results.append({"index": index, "success": False, **entry})
    return {
        "results": results,
        "count": len(results),
        "total_steps": total,
        "succeeded": False,
        "failed_index": index,
        "timed_out": False,
        "total_timing_ms": 50.0,
    }


class _Editor:
    """Records what is sent; ``chains`` holds the replies of the successive run_steps calls."""

    def __init__(self, *chains, errors=(), screenshot=None, more_errors=False):
        self.chains = list(chains)
        self.errors = list(errors)
        self.more_errors = more_errors
        self.screenshot = screenshot
        self.sent = []

    def send_command_once(self, command, params=None, timeout=None):
        self.sent.append((command, params, timeout))
        if command == "editor.get_recent_logs":
            if params.get("count_only"):
                return {"success": True, "data": {"latest_cursor": 40}}
            return {"success": True, "data": {"entries": self.errors, "has_more": self.more_errors}}
        assert command == "run_steps", command
        reply = self.chains.pop(0)
        if isinstance(reply, Exception):
            raise reply
        return {"success": True, "data": reply}

    def send_command(self, command, params=None, timeout=None):
        self.sent.append((command, params, timeout))
        assert command == "editor.capture_screenshot", command
        if self.screenshot is None:
            raise UECommandError(command, "SCREENSHOT_FAILED", "no viewport")
        return {"success": True, "data": {"path": self.screenshot, "width": 32, "height": 16}}

    def commands(self):
        return [command for command, _, _ in self.sent]

    def chain_params(self):
        return [params for command, params, _ in self.sent if command == "run_steps"]


@pytest.fixture
def project(tmp_path, monkeypatch):
    monkeypatch.setenv("CORTEX_PROJECT_DIR", str(tmp_path))
    folder = tmp_path / ".cortex" / "scenarios"
    folder.mkdir(parents=True)

    def save(name, body):
        text = body if isinstance(body, str) else json.dumps(body)
        (folder / f"{name}.json").write_text(text, encoding="utf-8-sig")

    return save


def _tool(editor):
    registrar = _Registrar()
    register_scenario_compose_tools(registrar, editor)
    return registrar.tools["scenario_compose"]


_SAVED = {
    "description": "open the inventory",
    "params": {"item": "Sword", "wait_seconds": 2, "who": None},
    "steps": [
        {"wait": {"type": "delay", "timeout": "${wait_seconds}"}},
        {"command": "t.open", "params": {"label": "${who}'s ${item} x${wait_seconds}", "ref": "$steps[0].data.a"},
         "expect": {"item": "${item}"}},
    ],
    "teardown": [{"command": "editor.stop_pie"}],
    "timeout_seconds": 90,
}


def test_pass_is_one_line_and_runs_the_saved_steps_then_the_teardown(project):
    project("inventory", _SAVED)
    editor = _Editor(_passed("qa.wait_for", "t.open"), _passed("editor.stop_pie"))

    reply = _tool(editor)(scenario_name="inventory", params={"who": "Ana"})

    assert json.loads(reply) == {"scenario": "inventory", "passed": True, "steps": 2, "ms": 1234}
    assert "\n" not in reply
    chain, teardown = editor.chain_params()
    assert chain == {
        "steps": [
            {"wait": {"type": "delay", "timeout": 2}},
            {"command": "t.open", "params": {"label": "Ana's Sword x2", "ref": "$steps[0].data.a"},
             "expect": {"item": "Sword"}},
        ],
        "timeout_seconds": 90,
    }
    assert teardown == {"steps": [{"command": "editor.stop_pie"}], "stop_on_error": False}
    assert "editor.capture_screenshot" not in editor.commands()
    run_steps_windows = [timeout for command, _, timeout in editor.sent if command == "run_steps"]
    assert run_steps_windows[0] == 120.0


def test_failure_reports_the_step_its_state_new_errors_and_a_picture_before_teardown(project, tmp_path):
    project("inventory", _SAVED)
    png = tmp_path / "shot.png"
    Image.new("RGB", (32, 16), "red").save(png)
    editor = _Editor(
        _failed_at(
            1, 2, command="t.open", error_code="ASSERTION_FAILED", error_message="expect data.item",
            data={"item": "Axe"}, details={"path": "item", "expected": "Sword", "actual": "Axe"},
        ),
        _passed("editor.stop_pie"),
        errors=[{"severity": "error", "category": "LogGame", "message": "x" * 900, "cursor": 41}],
        more_errors=True,
        screenshot=str(png),
    )

    reply = _tool(editor)(scenario_name="inventory", params={"who": "Ana"})

    assert isinstance(reply, CallToolResult)
    assert reply.isError is False
    text, image = reply.content
    assert image.type == "image" and image.mimeType == "image/png"
    payload = json.loads(text.text)
    assert payload["passed"] is False
    assert payload["failed_step"] == 1
    assert payload["command"] == "t.open"
    assert payload["params"]["label"] == "Ana's Sword x2"
    assert payload["error_code"] == "ASSERTION_FAILED"
    assert payload["state"] == {"item": "Axe"}
    assert payload["details"]["actual"] == "Axe"
    assert payload["new_errors"] == ["LogGame: " + "x" * 491]
    assert payload["new_errors_truncated"] is True
    assert payload["screenshot"] == str(png)
    order = editor.commands()
    assert order.index("editor.capture_screenshot") < len(order) - 1
    assert order[-1] == "run_steps"
    log_read = [params for command, params, _ in editor.sent if command == "editor.get_recent_logs"][-1]
    assert log_read == {"severity": "error", "since_cursor": 40, "since_seconds": -1, "limit": 10}


def test_failure_without_a_picture_is_a_text_reply(project):
    project("s", {"steps": [{"wait": {"type": "widget_visible", "name": "Inv"}}]})
    editor = _Editor(_failed_at(
        0, 1, command="qa.wait_for", error_code="CONDITION_TIMEOUT", error_message="not met",
        data={"condition_met": False},
    ))

    payload = json.loads(_tool(editor)(scenario_name="s"))

    assert payload["failed_step"] == 0
    assert payload["params"] == {"type": "widget_visible", "name": "Inv"}
    assert payload["new_errors"] == []
    assert "screenshot" not in payload
    assert "SCREENSHOT_FAILED" not in json.dumps(payload.get("state"))
    assert "no viewport" in payload["screenshot_error"]


def test_budget_that_runs_out_between_steps_names_the_step_that_did_not_run():
    data = _passed("t.a")
    data.update(total_steps=2, succeeded=False, timed_out=True)
    editor = _Editor(data)

    payload = json.loads(_tool(editor)(scenario_name="inline", steps=[{"command": "t.a"}, {"command": "t.b"}]))

    assert payload["passed"] is False
    assert payload["failed_step"] == 1
    assert payload["command"] == "t.b"
    assert payload["error_code"] == "TIMEOUT"


def test_teardown_failures_are_listed_without_changing_the_verdict(project):
    project("s", {"steps": [{"command": "t.a"}], "teardown": [{"command": "editor.stop_pie"}]})
    editor = _Editor(
        _passed("t.a"),
        _failed_at(0, 1, command="editor.stop_pie", error_code="PIE_NOT_ACTIVE", error_message="no PIE"),
    )

    payload = json.loads(_tool(editor)(scenario_name="s"))

    assert payload["passed"] is True
    assert payload["teardown_errors"] == ["teardown[0] editor.stop_pie: PIE_NOT_ACTIVE no PIE"]


def test_verbose_adds_every_step_result():
    editor = _Editor(_passed("t.a"))

    payload = json.loads(_tool(editor)(scenario_name="inline", steps=[{"command": "t.a"}], verbose=True))

    assert [r["command"] for r in payload["results"]] == ["t.a"]


@pytest.mark.parametrize(
    "error,code",
    [
        (ConnectionError("socket closed"), "UNKNOWN_OUTCOME"),
        (UECommandNotDispatchedError("no editor"), "CONNECTION_ERROR"),
        (UECommandError("run_steps", "INVALID_FIELD", "steps[0]: nope"), "INVALID_FIELD"),
    ],
)
def test_a_chain_without_a_reply_is_not_replayed_and_runs_no_teardown(project, error, code):
    project("s", {"steps": [{"command": "t.a"}], "teardown": [{"command": "editor.stop_pie"}]})
    editor = _Editor(error)

    payload = json.loads(_tool(editor)(scenario_name="s"))

    assert payload["_error"] == code
    assert editor.commands().count("run_steps") == 1


@pytest.mark.parametrize(
    "step",
    [
        {"command": "graph.apply_patch"},
        {"command": "graph.apply_text"},
        {"command": "replay.start_replay"},
        {"command": "automation.run_tests"},
        {"command": "core.validate_assets", "params": {"fix": True}},
    ],
)
@pytest.mark.parametrize("key", ["steps", "teardown"])
def test_one_shot_steps_are_refused_before_anything_is_sent(project, key, step):
    project("s", {"steps": [{"command": "t.a"}], **{key: [step]}})
    editor = _Editor()

    payload = json.loads(_tool(editor)(scenario_name="s"))

    assert payload["_error"] == "INVALID_OPERATION"
    assert "scenario" in payload["_message"]
    assert editor.sent == []


@pytest.mark.parametrize(
    "body,params,expected",
    [
        ("{not json", None, "not valid JSON"),
        ([1], None, "JSON object"),
        ({"steps": []}, None, "steps"),
        ({"steps": [{"command": "t.a"}], "tear_down": []}, None, "tear_down"),
        ({"steps": [{"command": "t.a"}], "teardown": [{}]}, None, "teardown[0]"),
        ({"steps": [{"command": "t.a", "note": "x"}]}, None, "steps[0]"),
        ({"steps": [{"wait": {"type": "delay"}, "expect": {"a": 1}}]}, None, "steps[0]"),
        ({"steps": [{"command": "t.a", "params": {"a": "${missing}"}}]}, None, "missing"),
        ({"steps": [{"command": "t.a"}]}, {"extra": 1}, "extra"),
        ({"params": {"who": None}, "steps": [{"command": "t.a"}]}, None, "who"),
        ({"steps": [{"command": "t.a"}], "timeout_seconds": "9"}, None, "timeout_seconds"),
        ({"steps": [{"command": "t.a"}], "params": []}, None, "params"),
    ],
)
def test_a_broken_scenario_is_refused_before_anything_is_sent(project, body, params, expected):
    project("s", body)
    editor = _Editor()

    payload = json.loads(_tool(editor)(scenario_name="s", params=params))

    assert payload["_error"] == "INVALID_FIELD"
    assert expected in payload["_message"]
    assert editor.sent == []


def test_unknown_name_lists_the_saved_ones(project):
    project("inventory_open", {"steps": [{"command": "t.a"}]})
    project("menu", {"steps": [{"command": "t.a"}]})

    payload = json.loads(_tool(_Editor())(scenario_name="inventroy"))

    assert payload["_error"] == "SCENARIO_NOT_FOUND"
    assert "inventory_open, menu" in payload["_message"]


@pytest.mark.parametrize("name", ["../config", "a/b", "", "a.json"])
def test_a_name_cannot_leave_the_scenario_folder(project, name):
    payload = json.loads(_tool(_Editor())(scenario_name=name))

    assert payload["_error"] == "INVALID_FIELD"


def test_inline_steps_run_as_sent_and_take_no_params():
    editor = _Editor(_passed("t.a"))
    steps = [{"command": "t.a", "params": {"text": "${kept}"}}]

    payload = json.loads(_tool(editor)(scenario_name="inline", steps=steps))

    assert payload["passed"] is True
    assert editor.chain_params() == [{"steps": steps}]

    refused = json.loads(_tool(MagicMock())(scenario_name="inline", steps=steps, params={"a": 1}))
    assert refused["_error"] == "INVALID_FIELD"


def test_a_huge_state_and_huge_results_are_cut_and_say_so():
    editor = _Editor(_failed_at(
        0, 1, command="t.read", error_code="ASSERTION_FAILED", error_message="m",
        data={"blob": "x" * 60_000},
    ))

    reply = _tool(editor)(scenario_name="inline", steps=[{"command": "t.read"}], verbose=True)

    payload = json.loads(reply)
    assert payload["failed_step"] == 0
    assert payload["state"]["truncated_from_chars"] > 60_000
    assert len(payload["state"]["start"]) == 4_000
    assert payload["results_data_omitted"] is True
    assert payload["results"] == [
        {"index": 0, "command": "t.read", "success": False, "error_code": "ASSERTION_FAILED"}
    ]
    assert len(reply) < 40_000


class _NoLog(_Editor):
    def send_command_once(self, command, params=None, timeout=None):
        if command == "editor.get_recent_logs":
            raise RuntimeError("no log reader")
        return super().send_command_once(command, params, timeout)


def test_an_unreadable_log_is_said_not_reported_as_no_errors():
    editor = _NoLog(_failed_at(0, 1, command="t.a", error_code="X", error_message="m"))

    payload = json.loads(_tool(editor)(scenario_name="inline", steps=[{"command": "t.a"}]))

    assert "new_errors" not in payload
    assert "new_errors_unavailable" in payload


def test_a_lost_teardown_reply_is_listed_and_the_verdict_kept(project):
    project("s", {"steps": [{"command": "t.a"}], "teardown": [{"command": "editor.stop_pie"}]})
    editor = _Editor(_passed("t.a"), ConnectionError("socket closed"))

    payload = json.loads(_tool(editor)(scenario_name="s"))

    assert payload["passed"] is True
    assert payload["teardown_errors"] == ["teardown: socket closed"]


class _EvictedLog(_Editor):
    def send_command_once(self, command, params=None, timeout=None):
        if command == "editor.get_recent_logs" and not params.get("count_only"):
            return {"data": {"entries": [], "has_more": True, "lost_before_cursor": True}}
        return super().send_command_once(command, params, timeout)


def test_cut_and_evicted_log_lines_are_marked():
    editor = _EvictedLog(_failed_at(0, 1, command="t.a", error_code="X", error_message="m"))

    payload = json.loads(_tool(editor)(scenario_name="inline", steps=[{"command": "t.a"}]))

    assert payload["new_errors"] == []
    assert payload["new_errors_truncated"] is True
    assert payload["new_errors_lost"] is True


@pytest.mark.parametrize("command", ["core.run_steps", "batch", "core.batch_query"])
def test_a_teardown_the_chain_would_refuse_sends_nothing(project, command):
    project("s", {"steps": [{"command": "editor.start_pie"}], "teardown": [{"command": command}]})
    editor = _Editor()

    payload = json.loads(_tool(editor)(scenario_name="s"))

    assert payload["_error"] == "INVALID_OPERATION"
    assert editor.sent == []


def test_a_step_that_is_malformed_after_substitution_sends_nothing(project):
    project("s", {
        "params": {"cmd": "editor.stop_pie"},
        "steps": [{"command": "editor.start_pie"}],
        "teardown": [{"command": "${cmd}"}],
    })
    editor = _Editor()

    payload = json.loads(_tool(editor)(scenario_name="s", params={"cmd": ""}))

    assert payload["_error"] == "INVALID_FIELD"
    assert editor.sent == []


@pytest.mark.parametrize("timeout", ["0", "-1", "601", "NaN", "Infinity"])
def test_a_timeout_the_chain_would_refuse_sends_nothing(project, timeout):
    project("s", '{"steps": [{"command": "t.a"}], "timeout_seconds": %s}' % timeout)
    editor = _Editor()

    payload = json.loads(_tool(editor)(scenario_name="s"))

    assert payload["_error"] == "INVALID_FIELD"
    assert editor.sent == []


def test_a_failure_too_large_for_one_reply_keeps_the_verdict_and_names_what_it_left_out(project):
    big = {"blob": '"' * 3_000}
    project("s", {
        "steps": [{"command": "t.read", "params": big}],
        "teardown": [{"command": "t.clean"}] * 12,
    })
    failed_teardown = {
        "results": [
            {"index": i, "command": "t.clean", "success": False, "error_code": "X", "error_message": '"' * 900}
            for i in range(12)
        ],
        "count": 12,
        "total_steps": 12,
        "succeeded": False,
        "timed_out": False,
    }
    editor = _Editor(
        _failed_at(
            0, 1, command="t.read", error_code="ASSERTION_FAILED", error_message='"' * 3_000,
            data=big, details=big,
        ),
        failed_teardown,
        errors=[{"category": "c" * 900, "message": '"' * 900}] * 10,
    )

    reply = _tool(editor)(scenario_name="s", verbose=True)

    payload = json.loads(reply)
    assert payload["passed"] is False
    assert payload["failed_step"] == 0
    assert payload["omitted"]
    assert payload["teardown_errors_truncated"] is True
    assert len(reply) <= 40_000


def test_log_lines_are_cut_whole(project):
    editor = _Editor(
        _failed_at(0, 1, command="t.a", error_code="X", error_message="m"),
        errors=[{"category": "c" * 900, "message": "m" * 900}],
    )

    payload = json.loads(_tool(editor)(scenario_name="inline", steps=[{"command": "t.a"}]))

    assert len(payload["new_errors"][0]) == 500


def test_a_chain_refused_midway_says_no_teardown_was_sent(project):
    project("s", {"steps": [{"command": "t.a"}], "teardown": [{"command": "editor.stop_pie"}]})
    editor = _Editor(UECommandError("run_steps", "BLUEPRINT_BREAKPOINT_HIT", "paused"))

    payload = json.loads(_tool(editor)(scenario_name="s"))

    assert payload["_error"] == "BLUEPRINT_BREAKPOINT_HIT"
    assert "No teardown was sent" in payload["_message"]
    assert len(editor.chain_params()) == 1


def test_an_overlong_name_command_and_teardown_error_are_cut(project):
    project("s", {"steps": [{"command": "t." + "a" * 60_000}], "teardown": [{"command": "editor.stop_pie"}]})
    failed = _failed_at(0, 1, error_code="X", error_message="m")
    editor = _Editor(failed, ConnectionError("x" * 60_000))

    payload = json.loads(_tool(editor)(scenario_name="s"))

    assert payload["passed"] is False
    assert len(payload["command"]) == 200
    assert len(payload["teardown_errors"][0]) == 500
    assert len(payload["screenshot_error"]) <= 500

    inline = json.loads(_tool(_Editor(failed))(scenario_name="n" * 60_000, steps=[{"command": "t.a"}]))

    assert inline["passed"] is False
    assert len(inline["scenario"]) == 200
