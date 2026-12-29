"""Inline PNG delivery for editor_cmd capture commands (issue #445).

The native capture commands keep writing the full-resolution PNG and returning their JSON
payload. This module owns the MCP-layer options (`inline`, `max_width`, `max_bytes`): it
validates them without touching caller params, returns a stripped copy for native dispatch,
downscales a copy of the PNG for the MCP image content block, and reports the delivered bounds.
"""

from __future__ import annotations

import base64
import io
from dataclasses import dataclass
from pathlib import Path

from mcp.types import CallToolResult, ImageContent, TextContent
from PIL import Image

from .response import compact_json
from .tool_output import canonical_failure

CAPTURE_COMMANDS = frozenset({"capture_screenshot", "capture_editor_panel"})
_INLINE_OPTION_KEYS = ("inline", "max_width", "max_bytes")

DEFAULT_MAX_WIDTH = 1280
# Screenshots are the common case and image tokens grow with the pixel count (#529);
# editor panels keep the wider default so their text stays readable.
SCREENSHOT_DEFAULT_MAX_WIDTH = 800
MIN_MAX_WIDTH = 16
MAX_MAX_WIDTH = 16384
DEFAULT_MAX_BYTES = 1024 * 1024
MIN_MAX_BYTES = 256
MAX_MAX_BYTES = 32 * 1024 * 1024

_PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
_SHRINK_FACTOR = 0.85


class CaptureOptionError(ValueError):
    """Invalid inline capture option supplied by the caller."""


class InlineDeliveryError(RuntimeError):
    """The captured PNG could not be read, validated or delivered inline."""


@dataclass(frozen=True)
class CaptureInlineOptions:
    max_width: int = DEFAULT_MAX_WIDTH
    max_bytes: int = DEFAULT_MAX_BYTES


@dataclass(frozen=True)
class InlineImage:
    data: bytes
    width: int
    height: int
    downscaled: bool


def _bounded_int(name: str, value: object, lower: int, upper: int) -> int:
    if isinstance(value, bool) or not isinstance(value, int):
        raise CaptureOptionError(f"{name} must be an integer")
    if value < lower or value > upper:
        raise CaptureOptionError(f"{name} must be between {lower} and {upper}")
    return value


def split_capture_params(
    params: dict, command: str
) -> tuple[dict, CaptureInlineOptions | None]:
    """Validate the MCP-only options and return ``(native_params, inline_options)``.

    ``native_params`` is always a new dict without the MCP-only keys so the caller's params are
    never mutated and the native command contract keeps its declared parameter set.
    ``inline_options`` is ``None`` when ``inline`` is false (text-only path reply).
    """
    inline = params.get("inline", True)
    if not isinstance(inline, bool):
        raise CaptureOptionError("inline must be a boolean")

    has_max_width = "max_width" in params
    has_max_bytes = "max_bytes" in params
    max_width = (
        SCREENSHOT_DEFAULT_MAX_WIDTH if command == "capture_screenshot" else DEFAULT_MAX_WIDTH
    )
    max_bytes = DEFAULT_MAX_BYTES
    if has_max_width:
        max_width = _bounded_int("max_width", params["max_width"], MIN_MAX_WIDTH, MAX_MAX_WIDTH)
    if has_max_bytes:
        max_bytes = _bounded_int("max_bytes", params["max_bytes"], MIN_MAX_BYTES, MAX_MAX_BYTES)

    native_params = {
        key: value for key, value in params.items() if key not in _INLINE_OPTION_KEYS
    }
    if not inline:
        if has_max_width or has_max_bytes:
            raise CaptureOptionError("max_width and max_bytes require inline=true")
        return native_params, None
    return native_params, CaptureInlineOptions(max_width=max_width, max_bytes=max_bytes)


def _normalize_mode(image: Image.Image) -> Image.Image:
    if image.mode == "P":
        return image.convert("RGBA")
    if image.mode not in ("RGB", "RGBA", "L", "LA"):
        has_alpha = image.mode == "A" or "transparency" in image.info or (
            image.getbands() and "A" in image.getbands()
        )
        return image.convert("RGBA" if has_alpha else "RGB")
    return image


def _encode_png(image: Image.Image, size: tuple[int, int]) -> bytes:
    resized = image if size == image.size else image.resize(size, Image.Resampling.LANCZOS)
    buffer = io.BytesIO()
    resized.save(buffer, format="PNG")
    return buffer.getvalue()


def read_inline_png(path: str, options: CaptureInlineOptions) -> InlineImage:
    """Validate the PNG at ``path`` and return the bytes to inline under ``options``.

    Raises ``InlineDeliveryError`` for an unreadable, non-PNG or corrupt file, or when the
    image cannot fit ``max_bytes`` even at 1x1. The file on disk is never modified.
    """
    try:
        raw = Path(path).read_bytes()
    except OSError as exc:
        raise InlineDeliveryError(f"could not read the captured PNG at {path}: {exc}") from exc
    if not raw.startswith(_PNG_SIGNATURE):
        raise InlineDeliveryError(f"the captured file at {path} is not a PNG")

    try:
        # validate chunk CRCs first, then fully decode pixels in a second pass
        with Image.open(io.BytesIO(raw)) as probe:
            if probe.format != "PNG":
                raise InlineDeliveryError(f"the captured file at {path} is not a PNG")
            probe.verify()
        with Image.open(io.BytesIO(raw)) as decoded:
            if decoded.format != "PNG":
                raise InlineDeliveryError(f"the captured file at {path} is not a PNG")
            decoded.load()
            image = _normalize_mode(decoded)
            source_size = decoded.size
            if source_size[0] <= 0 or source_size[1] <= 0:
                raise InlineDeliveryError(f"the captured PNG at {path} has invalid dimensions")

            if len(raw) <= options.max_bytes and source_size[0] <= options.max_width:
                return InlineImage(
                    data=raw,
                    width=source_size[0],
                    height=source_size[1],
                    downscaled=False,
                )

            scale = min(1.0, options.max_width / source_size[0])
            width = max(1, int(round(source_size[0] * scale)))
            height = max(1, int(round(source_size[1] * scale)))
            width = min(options.max_width, width)

            delivered = _encode_png(image, (width, height))
            while len(delivered) > options.max_bytes:
                if width == 1 and height == 1:
                    raise InlineDeliveryError(
                        f"the capture at {path} cannot fit max_bytes={options.max_bytes} even at 1x1"
                    )
                next_width = max(1, int(width * _SHRINK_FACTOR))
                next_height = max(1, int(height * _SHRINK_FACTOR))
                if next_width == width and next_height == height:
                    next_width, next_height = 1, 1
                width, height = next_width, next_height
                delivered = _encode_png(image, (width, height))

            return InlineImage(
                data=delivered,
                width=width,
                height=height,
                downscaled=(width, height) != source_size,
            )
    except InlineDeliveryError:
        raise
    except Exception as exc:  # Pillow raises OSError/SyntaxError/ValueError/DecompressionBombError
        raise InlineDeliveryError(f"the captured file at {path} is not a valid PNG: {exc}") from exc


def build_inline_capture_result(
    data: dict, options: CaptureInlineOptions, *, path_key: str = "path", maps_to_viewport: bool = True
) -> CallToolResult:
    """Build the text metadata + image content result for the picture at ``data[path_key]``.

    ``maps_to_viewport`` is false for a composed picture, whose pixels are not viewport pixels.
    """
    path = data.get(path_key) if isinstance(data, dict) else None
    if not isinstance(path, str) or not path:
        raise InlineDeliveryError("the capture response has no path to read inline")
    image = read_inline_png(path, options)

    metadata = dict(data)
    metadata.update({
        "inline_width": image.width,
        "inline_height": image.height,
        "inline_bytes": len(image.data),
        "inline_mime_type": "image/png",
        "inline_downscaled": image.downscaled,
    })
    if maps_to_viewport:
        # Divide an image pixel by this to get the capture pixel (then add region.x/y).
        metadata["inline_scale"] = image.width / data["width"] if data.get("width") else 1.0
    return CallToolResult(
        content=[
            TextContent(type="text", text=compact_json(metadata)),
            ImageContent(
                type="image",
                data=base64.b64encode(image.data).decode("ascii"),
                mimeType="image/png",
            ),
        ],
        isError=False,
    )


def inline_delivery_failure(data: dict, message: str) -> dict:
    """Canonical failure object retaining the native capture metadata as non-reserved details."""
    details = data if isinstance(data, dict) else None
    return canonical_failure("INLINE_DELIVERY_FAILED", message, details)
