"""Contract tests for the editor perf capture commands (issue 448)."""

import json
from pathlib import Path

import pytest

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS

FIXTURES_DIR = Path(__file__).parent / "fixtures"

EXPECTED_PARAMS = {
    "get_frame_timing": {
        "frames": ("number", False),
        "source": ("string", False),
        "timeout_seconds": ("number", False),
    },
    "capture_gpu": {
        "frames": ("number", False),
        "passes": ("string", False),
        "top_n": ("number", False),
        "output_path": ("string", False),
        "timeout_seconds": ("number", False),
    },
    "csv_profile": {
        "seconds": ("number", False),
        "categories": ("array", False),
        "output_path": ("string", False),
        "timeout_seconds": ("number", False),
    },
    "memory": {
        "detail": ("string", False),
        "top_n": ("number", False),
        "output_path": ("string", False),
    },
    "trace_start": {
        "channels": ("array", False),
        "output_path": ("string", False),
    },
    "trace_stop": {
        "trace_id": ("string", True),
        "timeout_seconds": ("number", False),
    },
}


def _editor_commands():
    fixture = json.loads(
        (FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8")
    )
    return {command["name"]: command for command in fixture["domains"]["editor"]["commands"]}


@pytest.mark.parametrize("name", sorted(EXPECTED_PARAMS))
def test_fixture_declares_perf_command_and_params(name):
    command = _editor_commands()[name]
    params = {param["name"]: param for param in command.get("params", [])}
    assert set(params) == set(EXPECTED_PARAMS[name])
    for param_name, (param_type, required) in EXPECTED_PARAMS[name].items():
        assert params[param_name]["type"] == param_type
        assert params[param_name]["required"] is required


@pytest.mark.parametrize("name", sorted(EXPECTED_PARAMS))
def test_fallback_exposes_perf_command_and_params(name):
    fallback = {command["name"]: command for command in FALLBACK_COMMANDS["editor"]}
    command = fallback[name]
    params = {param["name"]: param for param in command.get("params", [])}
    assert set(params) == set(EXPECTED_PARAMS[name])


def test_get_frame_timing_documents_capture_stats_distinction():
    command = _editor_commands()["get_frame_timing"]
    description = command["description"].lower()
    assert "capture_stats" in description
    assert "gpu" in description


def test_capture_stats_stays_available_alongside_perf_commands():
    assert "capture_stats" in _editor_commands()


def test_capture_stats_not_replaced_by_perf_commands():
    assert "capture_stats" not in EXPECTED_PARAMS
