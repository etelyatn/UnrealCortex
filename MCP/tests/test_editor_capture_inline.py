"""Issue #445: editor_cmd capture commands return the PNG inline as an MCP image block.

Exercises the public route through the shipped ToolOutputRegistrar/FastMCP registration with a
scripted editor connection, plus one stdio MCP client against a real local TCP peer.
"""

from __future__ import annotations

import asyncio
import base64
import io
import json
import os
import shutil
import socket
import threading
from contextlib import asynccontextmanager
from pathlib import Path

import pytest
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client
from mcp.server.fastmcp import FastMCP
from mcp.types import CallToolResult, ImageContent, TextContent
from PIL import Image

import cortex_mcp.editor_capture as editor_capture
from cortex_mcp.tcp_client import INVOCATION_COMMAND, UECommandError
from cortex_mcp.tool_output import ToolOutputRegistrar
from cortex_mcp.tools.routers import register_router_tools


# --------------------------------------------------------------------------------------
# Helpers
# --------------------------------------------------------------------------------------


def _run(coro_factory):
    return asyncio.run(coro_factory())


def _pattern_image(width: int, height: int) -> Image.Image:
    image = Image.new("RGB", (width, height))
    pixels = image.load()
    for y in range(height):
        for x in range(width):
            pixels[x, y] = (
                (x * 37 + y * 11) % 256,
                (x * 5 + y * 53) % 256,
                (x * 97 + y * 3) % 256,
            )
    return image


def _write_png(path: Path, size=(96, 64), *, compress_level: int = 6) -> tuple[bytes, tuple[int, int]]:
    image = _pattern_image(*size)
    buffer = io.BytesIO()
    image.save(buffer, format="PNG", compress_level=compress_level)
    raw = buffer.getvalue()
    path.write_bytes(raw)
    return raw, size


def _native_data(path: Path, size: tuple[int, int], **extra) -> dict:
    data = {
        "path": str(path),
        "width": size[0],
        "height": size[1],
        "file_size_bytes": path.stat().st_size if path.exists() else 0,
        "capture_time_ms": 12.5,
        "source": "pie",
        "includes_ui": True,
        "view": "pie_game_camera",
        "pie_active": True,
        "camera_available": False,
        "camera_provenance": "unavailable",
    }
    data.update(extra)
    return data


class _FakeConnection:
    def __init__(self, data: dict | None = None, *, error: BaseException | None = None):
        self.data = data or {}
        self.error = error
        self.calls: list[tuple[str, dict]] = []
        self.recorded_sizes: list[tuple[str, str, int, int]] = []

    def send_command(self, command, params=None, timeout=None):
        self.calls.append((command, dict(params or {})))
        if self.error is not None:
            raise self.error
        return {"success": True, "data": dict(self.data)}

    def record_tool_invocation(self, tool_name, command, *, parallel=False):
        INVOCATION_COMMAND.set(command)

    def record_response_size(self, tool_name, qualified_command, json_chars, utf8_bytes):
        self.recorded_sizes.append((tool_name, qualified_command, json_chars, utf8_bytes))

    def invalidate_cache(self, *args, **kwargs):
        return 0


def _server(connection, *, response_mode="text", metrics=False):
    mcp = FastMCP("capture-inline-probe")
    registrar = ToolOutputRegistrar(
        mcp, connection, response_mode=response_mode, metrics=metrics
    )
    register_router_tools(registrar, connection, {"editor": "editor docs"}, ("editor",))
    return mcp


def _call(mcp, params, command="capture_screenshot"):
    return _run(lambda: mcp.call_tool("editor_cmd", {"command": command, "params": params}))


def _text_payload(result) -> tuple[dict, list]:
    texts = [block for block in result.content if isinstance(block, TextContent)]
    others = [block for block in result.content if not isinstance(block, TextContent)]
    assert len(texts) == 1, f"expected one text block, got {result.content!r}"
    return json.loads(texts[0].text), others


# --------------------------------------------------------------------------------------
# Acceptance: inline image block + metadata
# --------------------------------------------------------------------------------------


def test_capture_screenshot_returns_text_then_png_image_block(tmp_path):
    path = tmp_path / "shot.png"
    raw, size = _write_png(path, (96, 64))
    data = _native_data(path, size)
    connection = _FakeConnection(data)
    mcp = _server(connection)
    params = {"source": "pie"}
    original_params = dict(params)

    result = _call(mcp, params)

    assert isinstance(result, CallToolResult)
    assert result.isError is False
    assert len(result.content) == 2, f"expected text + image blocks, got {result.content!r}"
    text_block, image_block = result.content
    assert isinstance(text_block, TextContent)
    assert isinstance(image_block, ImageContent)
    assert image_block.type == "image"
    assert image_block.mimeType == "image/png"
    decoded = base64.b64decode(image_block.data)
    assert decoded == raw
    with Image.open(io.BytesIO(decoded)) as delivered:
        assert delivered.format == "PNG"
        assert delivered.size == (96, 64)

    metadata = json.loads(text_block.text)
    for key, value in data.items():
        assert metadata[key] == value
    assert metadata["inline_width"] == 96
    assert metadata["inline_height"] == 64
    assert metadata["inline_bytes"] == len(raw)
    assert metadata["inline_mime_type"] == "image/png"
    assert metadata["inline_downscaled"] is False

    assert connection.calls == [("editor.capture_screenshot", {"source": "pie"})]
    assert params == original_params
    assert path.read_bytes() == raw


def test_editor_source_metadata_stays_accurate_in_metadata_and_image(tmp_path):
    path = tmp_path / "editor.png"
    raw, size = _write_png(path, (120, 80))
    data = _native_data(
        path,
        size,
        source="editor",
        includes_ui=False,
        view="editor_camera",
        pie_active=False,
        camera_available=True,
        camera_provenance="editor_client",
    )
    connection = _FakeConnection(data)
    mcp = _server(connection)

    result = _call(mcp, {})

    metadata, others = _text_payload(result)
    assert result.isError is False
    assert len(others) == 1 and isinstance(others[0], ImageContent)
    assert metadata["source"] == "editor"
    assert metadata["includes_ui"] is False
    assert metadata["view"] == "editor_camera"
    assert base64.b64decode(others[0].data) == raw


def test_capture_screenshot_downscales_inline_copy_to_width_cap(tmp_path):
    path = tmp_path / "wide.png"
    raw, size = _write_png(path, (640, 360))
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection)

    result = _call(mcp, {"max_width": 160})

    metadata, others = _text_payload(result)
    assert len(others) == 1 and isinstance(others[0], ImageContent)
    assert metadata["width"] == 640 and metadata["height"] == 360
    assert metadata["inline_width"] == 160
    assert metadata["inline_height"] == 90
    assert metadata["inline_downscaled"] is True
    delivered = base64.b64decode(others[0].data)
    assert len(delivered) == metadata["inline_bytes"]
    with Image.open(io.BytesIO(delivered)) as image:
        assert image.format == "PNG"
        assert image.size == (160, 90)
    # The file on disk stays full resolution and byte-identical.
    assert path.read_bytes() == raw
    with Image.open(path) as full:
        assert full.size == (640, 360)


def test_capture_screenshot_downscales_inline_copy_to_byte_cap(tmp_path):
    path = tmp_path / "noisy.png"
    raw, size = _write_png(path, (320, 240))
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection)

    result = _call(mcp, {"max_bytes": 6000})

    metadata, others = _text_payload(result)
    assert len(others) == 1 and isinstance(others[0], ImageContent)
    delivered = base64.b64decode(others[0].data)
    assert metadata["inline_bytes"] == len(delivered)
    assert metadata["inline_bytes"] <= 6000
    assert metadata["inline_width"] <= 320
    assert metadata["inline_height"] <= 240
    assert metadata["inline_downscaled"] is True
    with Image.open(io.BytesIO(delivered)) as image:
        assert image.size == (metadata["inline_width"], metadata["inline_height"])
    assert path.read_bytes() == raw


def test_byte_cap_only_reencode_keeps_dimensions_and_marks_not_downscaled(tmp_path):
    path = tmp_path / "stored_uncompressed.png"
    raw, size = _write_png(path, (200, 120), compress_level=0)
    with Image.open(path) as image:
        buffer = io.BytesIO()
        image.save(buffer, format="PNG")
        compressed_len = len(buffer.getvalue())
    assert compressed_len < len(raw)
    max_bytes = compressed_len + 64
    assert max_bytes < len(raw)
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection)

    result = _call(mcp, {"max_bytes": max_bytes})

    metadata, others = _text_payload(result)
    assert len(others) == 1
    delivered = base64.b64decode(others[0].data)
    assert delivered != raw
    assert len(delivered) <= max_bytes
    assert metadata["inline_width"] == 200
    assert metadata["inline_height"] == 120
    assert metadata["inline_downscaled"] is False
    assert path.read_bytes() == raw


def test_combined_width_and_byte_caps_shrink_below_width_fit(tmp_path):
    path = tmp_path / "wide_noisy.png"
    raw, size = _write_png(path, (640, 360))
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection)

    result = _call(mcp, {"max_width": 160, "max_bytes": 512})

    metadata, others = _text_payload(result)
    assert len(others) == 1
    delivered = base64.b64decode(others[0].data)
    assert metadata["inline_bytes"] == len(delivered) <= 512
    assert metadata["inline_width"] <= 160
    assert metadata["inline_height"] <= 90
    assert (metadata["inline_width"], metadata["inline_height"]) != (160, 90)
    assert metadata["inline_downscaled"] is True
    with Image.open(io.BytesIO(delivered)) as image:
        assert image.size == (metadata["inline_width"], metadata["inline_height"])
    assert path.read_bytes() == raw


def test_extreme_aspect_ratio_byte_cap_shrinks_without_stalling(tmp_path):
    path = tmp_path / "strip.png"
    raw, size = _write_png(path, (500, 2))
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection)

    result = _call(mcp, {"max_bytes": 256})

    metadata, others = _text_payload(result)
    assert len(others) == 1
    delivered = base64.b64decode(others[0].data)
    assert metadata["inline_bytes"] == len(delivered) <= 256
    assert metadata["inline_width"] >= 1 and metadata["inline_height"] >= 1
    with Image.open(io.BytesIO(delivered)) as image:
        assert image.size == (metadata["inline_width"], metadata["inline_height"])
    assert path.read_bytes() == raw


# --------------------------------------------------------------------------------------
# inline=false and editor panel
# --------------------------------------------------------------------------------------


def test_inline_false_returns_only_the_prior_text_json(tmp_path):
    path = tmp_path / "shot.png"
    raw, size = _write_png(path, (80, 60))
    data = _native_data(path, size)
    connection = _FakeConnection(data)
    mcp = _server(connection)

    result = _call(mcp, {"inline": False, "source": "pie"})

    assert result.isError is False
    texts = [block for block in result.content if isinstance(block, TextContent)]
    images = [block for block in result.content if isinstance(block, ImageContent)]
    assert len(texts) == 1 and not images
    assert json.loads(texts[0].text) == data
    assert connection.calls == [("editor.capture_screenshot", {"source": "pie"})]
    assert path.read_bytes() == raw


@pytest.mark.parametrize("bounds", [{"max_width": 100}, {"max_bytes": 1024}, {"max_width": 100, "max_bytes": 1024}])
def test_bounds_with_inline_false_are_refused_before_dispatch(tmp_path, bounds):
    path = tmp_path / "shot.png"
    raw, size = _write_png(path)
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection)

    result = _call(mcp, {"inline": False, **bounds})

    payload, images = _text_payload(result)
    assert result.isError is True
    assert payload["success"] is False
    assert payload["_error"] == "INVALID_FIELD"
    assert not images
    assert connection.calls == []
    assert path.read_bytes() == raw


def test_capture_editor_panel_inlines_and_strips_mcp_options(tmp_path):
    path = tmp_path / "panel.png"
    raw, size = _write_png(path, (200, 100))
    data = {
        "path": str(path),
        "width": 200,
        "height": 100,
        "file_size_bytes": len(raw),
        "capture_time_ms": 3.0,
        "panel": "details",
        "widget_type": "SDetailsView",
        "window_title": "MI_Foo",
        "match_count": 1,
    }
    connection = _FakeConnection(data)
    mcp = _server(connection)
    params = {"panel": "details", "inline": True, "max_width": 50, "max_bytes": 500000}
    original = dict(params)

    result = _call(mcp, params, command="capture_editor_panel")

    metadata, others = _text_payload(result)
    assert result.isError is False
    assert len(others) == 1 and isinstance(others[0], ImageContent)
    assert metadata["panel"] == "details"
    assert metadata["widget_type"] == "SDetailsView"
    assert metadata["inline_width"] == 50
    assert metadata["inline_height"] == 25
    assert metadata["inline_downscaled"] is True
    delivered = base64.b64decode(others[0].data)
    with Image.open(io.BytesIO(delivered)) as image:
        assert image.size == (50, 25)
    assert connection.calls == [("editor.capture_editor_panel", {"panel": "details"})]
    assert params == original
    assert path.read_bytes() == raw


# --------------------------------------------------------------------------------------
# Validation and failure containment
# --------------------------------------------------------------------------------------


@pytest.mark.parametrize(
    "params",
    [
        {"inline": "yes"},
        {"inline": 1},
        {"max_width": True},
        {"max_width": 15},
        {"max_width": 16385},
        {"max_width": "100"},
        {"max_width": 100.5},
        {"max_bytes": True},
        {"max_bytes": 255},
        {"max_bytes": 33554433},
        {"max_bytes": -1},
        {"max_bytes": "1024"},
    ],
)
def test_invalid_inline_options_are_refused_before_dispatch(tmp_path, params):
    path = tmp_path / "shot.png"
    raw, size = _write_png(path)
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection)

    result = _call(mcp, params)

    payload, images = _text_payload(result)
    assert result.isError is True
    assert payload["success"] is False
    assert payload["_error"] == "INVALID_FIELD"
    assert not images
    assert connection.calls == []
    assert path.read_bytes() == raw


def test_native_failure_stays_text_only_and_keeps_its_code(tmp_path):
    connection = _FakeConnection(error=UECommandError(
        "editor.capture_screenshot", "PIE_NOT_ACTIVE", "source=pie requires a running PIE session", {}
    ))
    mcp = _server(connection)

    result = _call(mcp, {})

    payload, images = _text_payload(result)
    assert result.isError is True
    assert payload["_error"] == "PIE_NOT_ACTIVE"
    assert payload["_message"] == "source=pie requires a running PIE session"
    assert not images


def test_non_raising_native_failure_envelope_stays_text_only_with_its_code(tmp_path):
    class _EnvelopeFailureConnection(_FakeConnection):
        def send_command(self, command, params=None, timeout=None):
            self.calls.append((command, dict(params or {})))
            return {
                "success": False,
                "error": {
                    "code": "PIE_NOT_ACTIVE",
                    "message": "source=pie requires a running PIE session",
                    "details": {"source": "pie"},
                },
            }

    connection = _EnvelopeFailureConnection()
    mcp = _server(connection)

    result = _call(mcp, {"source": "pie"})

    payload, images = _text_payload(result)
    assert result.isError is True
    assert payload["_error"] == "PIE_NOT_ACTIVE"
    assert payload["source"] == "pie"
    assert not images
    assert connection.calls == [("editor.capture_screenshot", {"source": "pie"})]


def test_missing_and_non_png_paths_return_inline_delivery_failed(tmp_path):
    missing = tmp_path / "missing.png"
    connection = _FakeConnection(_native_data(missing, (100, 80), file_size_bytes=1234))
    mcp = _server(connection)

    result = _call(mcp, {})
    payload, images = _text_payload(result)
    assert result.isError is True
    assert payload["_error"] == "INLINE_DELIVERY_FAILED"
    assert payload["success"] is False
    assert payload["path"] == str(missing)
    assert payload["width"] == 100
    assert not images

    jpeg_path = tmp_path / "not_really_png.png"
    _pattern_image(40, 30).save(jpeg_path, format="JPEG")
    jpeg_bytes = jpeg_path.read_bytes()
    connection2 = _FakeConnection(_native_data(jpeg_path, (40, 30)))
    result2 = _call(_server(connection2), {})
    payload2, images2 = _text_payload(result2)
    assert result2.isError is True
    assert payload2["_error"] == "INLINE_DELIVERY_FAILED"
    assert not images2
    assert jpeg_path.read_bytes() == jpeg_bytes


def test_unmeetable_byte_cap_at_one_pixel_returns_inline_delivery_failed(tmp_path, monkeypatch):
    path = tmp_path / "shot.png"
    raw, size = _write_png(path, (100, 80))
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection)
    monkeypatch.setattr(editor_capture, "_encode_png", lambda image, dims: b"x" * 300)

    result = _call(mcp, {"max_bytes": 256})

    payload, images = _text_payload(result)
    assert result.isError is True
    assert payload["_error"] == "INLINE_DELIVERY_FAILED"
    assert "max_bytes" in payload["_message"]
    assert payload["path"] == str(path)
    assert not images
    assert path.read_bytes() == raw


def test_truncated_png_returns_inline_delivery_failed_and_keeps_file(tmp_path):
    path = tmp_path / "truncated.png"
    raw, size = _write_png(path, (120, 80))
    path.write_bytes(raw[: len(raw) // 2])
    truncated = path.read_bytes()
    connection = _FakeConnection(_native_data(path, size, file_size_bytes=len(truncated)))
    mcp = _server(connection)

    result = _call(mcp, {})

    payload, images = _text_payload(result)
    assert result.isError is True
    assert payload["_error"] == "INLINE_DELIVERY_FAILED"
    assert not images
    assert path.read_bytes() == truncated


# --------------------------------------------------------------------------------------
# Metrics and structured response mode
# --------------------------------------------------------------------------------------


def test_inline_result_in_structured_mode_keeps_text_and_image_blocks(tmp_path):
    path = tmp_path / "shot.png"
    raw, size = _write_png(path, (64, 48))
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection, response_mode="structured")

    result = _call(mcp, {})

    assert result.isError is False
    assert isinstance(result.content[0], TextContent)
    assert isinstance(result.content[1], ImageContent)
    assert result.structuredContent is None


def test_inline_metrics_count_the_metadata_text_not_the_image(tmp_path):
    path = tmp_path / "shot.png"
    raw, size = _write_png(path, (64, 48))
    connection = _FakeConnection(_native_data(path, size))
    mcp = _server(connection, metrics=True)

    result = _call(mcp, {})

    text = next(block.text for block in result.content if isinstance(block, TextContent))
    image = next(block for block in result.content if isinstance(block, ImageContent))
    cortex = result.meta["cortex"]
    assert cortex["json_chars"] == len(text)
    assert cortex["utf8_bytes"] == len(text.encode("utf-8"))
    assert len(image.data) > 100
    assert len(connection.recorded_sizes) == 1
    tool_name, qualified_command, chars, utf8 = connection.recorded_sizes[0]
    assert tool_name == "editor_cmd"
    assert qualified_command == "editor.capture_screenshot"
    assert (chars, utf8) == (len(text), len(text.encode("utf-8")))


# --------------------------------------------------------------------------------------
# Wire-level MCP stdio client against a real TCP peer
# --------------------------------------------------------------------------------------


def _tcp_read_request(conn: socket.socket, buffer: bytes):
    while b"\n" not in buffer:
        chunk = conn.recv(65536)
        if not chunk:
            return None, b""
        buffer += chunk
    line, buffer = buffer.split(b"\n", 1)
    return json.loads(line.decode("utf-8")), buffer


def _tcp_send(conn: socket.socket, message: dict) -> None:
    conn.sendall((json.dumps(message) + "\n").encode("utf-8"))


class _FakeEditorPeer:
    """Minimal TCP peer: handshake plus one editor.capture_screenshot reply."""

    def __init__(self, project_name: str, capture_data: dict):
        self.project_name = project_name
        self.capture_data = capture_data
        self.commands: list[str] = []
        self._stop = threading.Event()
        self._sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._sock.bind(("127.0.0.1", 0))
        self._sock.listen(4)
        self.port = self._sock.getsockname()[1]
        self._thread = threading.Thread(target=self._serve, daemon=True)

    def start(self):
        self._thread.start()
        return self

    def stop(self):
        self._stop.set()
        try:
            self._sock.close()
        except OSError:
            pass
        self._thread.join(timeout=3.0)

    def _serve(self):
        while not self._stop.is_set():
            try:
                self._sock.settimeout(0.25)
                conn, _ = self._sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            try:
                conn.settimeout(10.0)
                self._handle(conn)
            except (OSError, ValueError):
                pass
            finally:
                try:
                    conn.close()
                except OSError:
                    pass

    def _handle(self, conn):
        buffer = b""
        while True:
            request, buffer = _tcp_read_request(conn, buffer)
            if request is None:
                return
            command = request.get("command")
            self.commands.append(command)
            if command == "editor.capture_screenshot":
                data = self.capture_data
            elif command == "get_status":
                data = {"project_name": self.project_name, "subsystems": {"core": True}, "pid": 4321}
            elif command == "client_hello":
                data = {"client_id": "capture-inline-test"}
            else:
                data = {}
            _tcp_send(conn, {"id": request.get("id", ""), "success": True, "data": data})


def _uv_executable() -> str:
    override = os.environ.get("CORTEX_TEST_UV")
    if override:
        return override
    found = shutil.which("uv")
    if found:
        return found
    for candidate in (
        Path(os.environ.get("LOCALAPPDATA", "")) / "hermes" / "bin" / "uv.exe",
        Path.home() / ".local" / "bin" / "uv.exe",
    ):
        if candidate.is_file():
            return str(candidate)
    return "uv"


@asynccontextmanager
async def _open_stdio_client(project_dir: Path, port: int):
    env = dict(
        os.environ,
        CORTEX_PROJECT_DIR=str(project_dir),
        CORTEX_PORT=str(port),
        CORTEX_TOOLSET="all",
        CORTEX_RESPONSE_MODE="text",
        UV_NO_SYNC="1",
    )
    params = StdioServerParameters(
        command=_uv_executable(),
        args=["run", "--no-sync", "python", "-m", "cortex_mcp.server"],
        env=env,
        cwd=str(Path(__file__).resolve().parents[1]),
    )
    async with stdio_client(params) as (reader, writer):
        async with ClientSession(reader, writer) as session:
            await session.initialize()
            yield session


def test_stdio_client_receives_a_real_mcp_image_content_block(tmp_path):
    project = tmp_path / "CaptureInlineProj"
    (project / "Saved" / "Cortex").mkdir(parents=True)
    (project / ".cortex" / "schema").mkdir(parents=True)
    (project / "CaptureInlineProj.uproject").write_text("{}", encoding="utf-8")
    (project / "Saved" / "Cortex" / "capabilities-cache.json").write_text(
        json.dumps({"version": 1, "domains": {"editor": {"commands": []}}}),
        encoding="utf-8",
    )
    path = project / "Saved" / "shot.png"
    raw, size = _write_png(path, (72, 48))
    data = _native_data(path, size)
    peer = _FakeEditorPeer("CaptureInlineProj", data).start()

    async def scenario():
        async with _open_stdio_client(project, peer.port) as session:
            result = await session.call_tool(
                "editor_cmd", {"command": "capture_screenshot", "params": {}}
            )
            assert result.isError is False
            blocks = result.content
            assert len(blocks) == 2, f"expected text + image blocks, got {blocks!r}"
            assert blocks[0].type == "text"
            assert blocks[1].type == "image"
            assert blocks[1].mimeType == "image/png"
            decoded = base64.b64decode(blocks[1].data)
            assert decoded == raw
            metadata = json.loads(blocks[0].text)
            assert metadata["path"] == str(path)
            assert metadata["source"] == "pie"
            assert metadata["includes_ui"] is True
            assert metadata["inline_bytes"] == len(raw)
            assert "editor.capture_screenshot" in peer.commands

    try:
        _run(scenario)
    finally:
        peer.stop()


# --------------------------------------------------------------------------------------
# Issue #529: modest screenshot default and the applied scale
# --------------------------------------------------------------------------------------


@pytest.mark.parametrize(
    ("command", "expected_width"),
    [("capture_screenshot", 800), ("capture_editor_panel", 1280)],
)
def test_default_inline_width_is_modest_for_screenshots_only(tmp_path, command, expected_width):
    path = tmp_path / "wide.png"
    _, size = _write_png(path, (1600, 8))
    mcp = _server(_FakeConnection(_native_data(path, size)))

    metadata, _ = _text_payload(_call(mcp, {}, command=command))

    assert metadata["inline_width"] == expected_width
    assert metadata["inline_scale"] == expected_width / 1600


@pytest.mark.parametrize(("params", "scale"), [({}, 1.0), ({"max_width": 48}, 0.5)])
def test_inline_scale_maps_image_pixels_back_to_capture_pixels(tmp_path, params, scale):
    path = tmp_path / "shot.png"
    _, size = _write_png(path, (96, 64))
    mcp = _server(_FakeConnection(_native_data(path, size)))

    metadata, _ = _text_payload(_call(mcp, params))

    assert metadata["inline_scale"] == scale
