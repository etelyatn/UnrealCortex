"""Issue #531: a contact sheet of timed captures through editor_cmd capture_screenshot.

The fake editor behaves like the native command where it matters: it resolves a relative
output_path against the project directory, writes the PNG there and replies with the absolute path.
"""

from __future__ import annotations

import asyncio
import base64
import io
import json
from pathlib import Path

import pytest
from mcp.server.fastmcp import FastMCP
from mcp.types import ImageContent, TextContent
from PIL import Image

import cortex_mcp.capture_compose as capture_compose
from cortex_mcp.tcp_client import INVOCATION_COMMAND, UECommandError
from cortex_mcp.tool_output import ToolOutputRegistrar
from cortex_mcp.tools.routers import register_router_tools


class _FakeEditor:
    """Writes one solid-colour frame per capture; colours repeat past the list's end."""

    def __init__(self, project: Path, frames=None, *, size=(400, 200), region=None, fail_at=None):
        self.project = project
        self.frames = frames or [(200, 0, 0), (0, 200, 0), (0, 0, 200)]
        self.size = size
        self.region = region
        self.fail_at = fail_at
        self.calls: list[dict] = []

    def send_command(self, command, params=None, timeout=None):
        params = dict(params or {})
        self.calls.append(params)
        index = len(self.calls) - 1
        if index == self.fail_at:
            raise UECommandError(command, "PIE_NOT_ACTIVE", "PIE stopped", {})
        requested = Path(params.get("output_path") or "Saved/CortexScreenshots/cortex_now.png")
        path = requested if requested.is_absolute() else self.project / requested
        path.parent.mkdir(parents=True, exist_ok=True)
        frame = self.frames[index % len(self.frames)]
        image = frame if isinstance(frame, Image.Image) else Image.new("RGB", self.size, frame)
        image.save(path, format="PNG")
        data = {"path": str(path), "width": image.width, "height": image.height, "source": "pie"}
        if self.region:
            data["region"] = self.region
        return {"success": True, "data": data}

    def record_tool_invocation(self, tool_name, command, *, parallel=False):
        INVOCATION_COMMAND.set(command)

    def record_response_size(self, *args):
        pass

    def invalidate_cache(self, *args, **kwargs):
        return 0


class _Clock:
    def __init__(self):
        self.now = 100.0
        self.sleeps: list[float] = []

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.sleeps.append(seconds)
        self.now += seconds


@pytest.fixture
def clock(monkeypatch):
    fake = _Clock()
    monkeypatch.setattr(capture_compose, "time", fake)
    return fake


def _call(editor, params, command="capture_screenshot"):
    mcp = FastMCP("capture-sheet-probe")
    registrar = ToolOutputRegistrar(mcp, editor, response_mode="text", metrics=False)
    register_router_tools(registrar, editor, {"editor": "editor docs"}, ("editor",))
    return asyncio.run(mcp.call_tool("editor_cmd", {"command": command, "params": params}))


def _split(result) -> tuple[dict, list[Image.Image]]:
    payload = json.loads(next(b.text for b in result.content if isinstance(b, TextContent)))
    images = [
        Image.open(io.BytesIO(base64.b64decode(b.data))).convert("RGB")
        for b in result.content
        if isinstance(b, ImageContent)
    ]
    return payload, images


def test_frames_return_one_sheet_with_the_frames_in_order(tmp_path, clock):
    editor = _FakeEditor(tmp_path)

    payload, images = _split(_call(editor, {"frames": 3, "interval_ms": 100, "source": "pie"}))

    assert len(images) == 1
    sheet = images[0]
    # 3 frames: 2 columns, 2 rows of 400x200 frames, at most 1280 wide by default.
    assert payload["columns"] == 2
    assert payload["frame_count"] == 3
    assert sheet.width == payload["width"] <= 1280
    assert sheet.height == payload["height"]
    cell_width, cell_height = payload["cell_width"], payload["cell_height"]
    assert (cell_width, cell_height) == (400, 200)
    centres = [(200, 100), (400 + capture_compose.CELL_GAP + 200, 100), (200, 200 + capture_compose.CELL_GAP + 100)]
    assert [sheet.getpixel(c) for c in centres] == [(200, 0, 0), (0, 200, 0), (0, 0, 200)]

    assert payload["frame_times_ms"] == [0, 100, 200]
    assert clock.sleeps == [pytest.approx(0.1), pytest.approx(0.1)]
    for index in range(3):
        frame_path = Path(payload["frame_pattern"].replace("NN", f"{index:02d}"))
        with Image.open(frame_path) as frame:
            assert frame.size == (400, 200)
    with Image.open(payload["path"]) as on_disk:
        assert on_disk.size == sheet.size
    # MCP-only options never reach the editor, and every frame has its own file.
    assert [sorted(call) for call in editor.calls] == [["output_path", "source"]] * 3
    assert len({call["output_path"] for call in editor.calls}) == 3


def test_sheet_is_fitted_to_max_width(tmp_path, clock):
    editor = _FakeEditor(tmp_path, size=(1200, 700))

    payload, images = _split(_call(editor, {"frames": 4, "max_width": 640}))

    assert images[0].width == payload["width"] <= 640
    assert payload["cell_width"] == (640 - capture_compose.CELL_GAP) // 2
    assert payload["cell_height"] == round(700 * payload["cell_width"] / 1200)


def test_default_interval_and_output_path_name_the_sheet(tmp_path, clock):
    editor = _FakeEditor(tmp_path)
    target = tmp_path / "shots" / "jump.png"

    payload, _ = _split(_call(editor, {"frames": 2, "output_path": str(target)}))

    assert Path(payload["path"]) == target
    assert target.is_file()
    assert (tmp_path / "shots" / "jump_frame00.png").is_file()
    assert (tmp_path / "shots" / "jump_frame01.png").is_file()
    assert payload["frame_times_ms"] == [0, capture_compose.DEFAULT_INTERVAL_MS]


def test_two_sheets_do_not_share_file_names(tmp_path, clock):
    editor = _FakeEditor(tmp_path)

    first, _ = _split(_call(editor, {"frames": 2}))
    second, _ = _split(_call(editor, {"frames": 2}))

    assert first["path"] != second["path"]


def test_inline_false_writes_the_sheet_and_returns_no_image(tmp_path, clock):
    payload, images = _split(_call(_FakeEditor(tmp_path), {"frames": 2, "inline": False}))

    assert not images
    assert Path(payload["path"]).is_file()


def test_a_failed_frame_returns_the_editor_error(tmp_path, clock):
    editor = _FakeEditor(tmp_path, fail_at=1)

    result = _call(editor, {"frames": 3})

    payload, images = _split(result)
    assert result.isError is True
    assert payload["_error"] == "PIE_NOT_ACTIVE"
    assert not images
    assert len(editor.calls) == 2


@pytest.mark.parametrize(
    "params",
    [
        {"frames": 1},
        {"frames": 17},
        {"frames": True},
        {"frames": "3"},
        {"frames": 3, "interval_ms": -1},
        {"frames": 3, "interval_ms": 5001},
        {"frames": 16, "interval_ms": 2001},
        {"interval_ms": 100},
        {"frames": 3, "compare_to": "C:/a.png"},
        {"frames": 3, "output_path": 5},
    ],
)
def test_invalid_sheet_options_are_refused_before_capture(tmp_path, clock, params):
    editor = _FakeEditor(tmp_path)

    result = _call(editor, params)

    payload, images = _split(result)
    assert result.isError is True
    assert payload["_error"] == "INVALID_FIELD"
    assert not images
    assert editor.calls == []


def test_surrounding_whitespace_in_output_path_is_trimmed_like_the_editor_does(tmp_path, clock):
    target = tmp_path / "shot.png"

    payload, _ = _split(_call(_FakeEditor(tmp_path), {"frames": 2, "output_path": f" {target} "}))

    assert Path(payload["path"]) == target
    assert target.is_file()
    assert (tmp_path / "shot_frame01.png").is_file()


def test_a_directory_as_sheet_path_is_refused_without_leaving_frames(tmp_path, clock):
    directory = tmp_path / "shots"
    directory.mkdir()
    editor = _FakeEditor(tmp_path)

    result = _call(editor, {"frames": 3, "output_path": str(directory)})

    payload, _ = _split(result)
    assert result.isError is True
    assert payload["_error"] == "INVALID_FIELD"
    assert len(editor.calls) == 1
    assert list(tmp_path.glob("shots_frame*")) == []
