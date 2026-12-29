"""Contact sheets and before/after comparison of editor_cmd capture_screenshot (issue #531).

The native command captures one picture. This module takes several of them at an interval and
joins them into one PNG, or compares one with an earlier capture and writes a side-by-side PNG
only when they differ, so nobody has to open each picture or script the composition.
"""

from __future__ import annotations

import math
import os
import time
import uuid
from collections.abc import Callable
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw

from .editor_capture import CaptureOptionError

# Two or more pictures share the image, so they get more width than one screenshot does.
DEFAULT_MAX_WIDTH = 1280
DEFAULT_INTERVAL_MS = 250
MIN_FRAMES = 2
MAX_FRAMES = 16
MAX_INTERVAL_MS = 5000
MAX_SPAN_MS = 30000
CELL_GAP = 4
# Largest per-channel difference (0-255) that still counts as the same pixel.
DEFAULT_TOLERANCE = 16

_COMPOSE_KEYS = ("frames", "interval_ms", "compare_to", "tolerance")
_OUTLINE_COLOUR = (255, 0, 255)
_FRAME_SUFFIX = "_frame{:02d}"
_GAP_COLOUR = (64, 64, 64)
# Per-frame facts that do not describe the sheet.
_FRAME_ONLY_KEYS = ("path", "width", "height", "file_size_bytes", "capture_time_ms", "window_title")


class ComposeError(RuntimeError):
    """A captured PNG could not be read, or the composed picture could not be written."""


@dataclass(frozen=True)
class SheetOptions:
    frames: int
    interval_ms: int


@dataclass(frozen=True)
class CompareOptions:
    compare_to: str
    tolerance: int
    # Read before the capture, which may write over the same file.
    baseline: Image.Image


def _bounded_int(name: str, value: object, lower: int, upper: int) -> int:
    if isinstance(value, bool) or not isinstance(value, int) or not lower <= value <= upper:
        raise CaptureOptionError(f"{name} must be an integer between {lower} and {upper}")
    return value


def split_compose_params(params: dict) -> tuple[dict, SheetOptions | CompareOptions | None]:
    """Validate the sheet and comparison options and return ``(remaining_params, options)``."""
    remaining = {key: value for key, value in params.items() if key not in _COMPOSE_KEYS}
    if "frames" in params and "compare_to" in params:
        raise CaptureOptionError("Pass frames or compare_to, not both")
    if "interval_ms" in params and "frames" not in params:
        raise CaptureOptionError("interval_ms requires frames")
    if "tolerance" in params and "compare_to" not in params:
        raise CaptureOptionError("tolerance requires compare_to")
    if "compare_to" in params:
        return remaining, _compare_options(params)
    if "frames" not in params:
        return remaining, None

    frames = _bounded_int("frames", params["frames"], MIN_FRAMES, MAX_FRAMES)
    interval_ms = _bounded_int(
        "interval_ms", params.get("interval_ms", DEFAULT_INTERVAL_MS), 0, MAX_INTERVAL_MS
    )
    if (frames - 1) * interval_ms > MAX_SPAN_MS:
        raise CaptureOptionError(f"(frames - 1) * interval_ms must not exceed {MAX_SPAN_MS}")
    return remaining, SheetOptions(frames=frames, interval_ms=interval_ms)


def _compare_options(params: dict) -> CompareOptions:
    compare_to = params["compare_to"]
    if not isinstance(compare_to, str) or not Path(compare_to).is_absolute():
        raise CaptureOptionError("compare_to must be the absolute path of an earlier capture")
    try:
        baseline = _read_frame(compare_to)
    except ComposeError as exc:
        raise CaptureOptionError(str(exc)) from exc
    tolerance = _bounded_int("tolerance", params.get("tolerance", DEFAULT_TOLERANCE), 0, 255)
    return CompareOptions(compare_to=compare_to, tolerance=tolerance, baseline=baseline)


def _new_output_path(prefix: str) -> str:
    # The editor's own default name is per second, so two captures could share one file.
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    return f"Saved/CortexScreenshots/{prefix}_{stamp}_{uuid.uuid4().hex[:6]}.png"


def _requested_output_path(params: dict) -> str:
    requested = params.get("output_path", "")
    if not isinstance(requested, str):
        raise CaptureOptionError("output_path must be a string")
    return requested


def _split_output_path(params: dict) -> tuple[str, str]:
    """``(stem, suffix)`` of the sheet file the caller asked for, or of a new one."""
    # Trimmed as the editor trims it, so the sheet lands next to the frames.
    requested = _requested_output_path(params)
    requested = requested.strip() if requested else _new_output_path("sheet")
    name = requested.replace("\\", "/").rsplit("/", 1)[-1]
    if name.strip() in ("", ".", ".."):
        raise CaptureOptionError(f"output_path must include a file name: {requested}")
    dot = name.rfind(".")
    suffix = name[dot:] if dot > 0 else ""
    return requested[: len(requested) - len(suffix)], suffix


def _read_frame(path: object) -> Image.Image:
    if not isinstance(path, str) or not path:
        raise ComposeError("the capture response has no path")
    try:
        with Image.open(path, formats=["PNG"]) as image:
            return image.convert("RGB")
    except Exception as exc:  # Pillow raises OSError/SyntaxError/ValueError on a bad file
        raise ComposeError(f"could not read the captured PNG at {path}: {exc}") from exc


def _save(image: Image.Image, path: str) -> None:
    try:
        image.save(path, format="PNG")
    except (OSError, ValueError) as exc:
        raise ComposeError(f"could not write {path}: {exc}") from exc


def _label(draw: ImageDraw.ImageDraw, origin: tuple[int, int], text: str) -> None:
    left, top, right, bottom = draw.textbbox((origin[0] + 3, origin[1] + 2), text)
    draw.rectangle((origin[0], origin[1], right + 3, bottom + 2), fill=(0, 0, 0))
    draw.text((left, origin[1] + 2), text, fill=(255, 255, 255))


def _sheet_stem(first_frame_path: str, suffix: str) -> str:
    """The editor resolved the path, so the sheet goes next to the frames it wrote."""
    frame_tail = _FRAME_SUFFIX.format(0) + suffix
    if not first_frame_path.endswith(frame_tail):
        raise ComposeError(f"the editor wrote an unexpected frame path: {first_frame_path}")
    stem = first_frame_path[: len(first_frame_path) - len(frame_tail)]
    if os.path.isdir(stem + suffix):
        os.remove(first_frame_path)
        raise CaptureOptionError(f"output_path must be a file path, not a directory: {stem + suffix}")
    return stem


def capture_sheet(
    capture: Callable[[dict], dict], params: dict, options: SheetOptions, max_width: int
) -> dict:
    """Capture ``options.frames`` pictures and join them into one sheet at most ``max_width`` wide."""
    stem, suffix = _split_output_path(params)
    frames: list[Image.Image] = []
    times: list[float] = []
    first_data: dict = {}
    start = time.monotonic()
    for index in range(options.frames):
        delay = start + index * options.interval_ms / 1000 - time.monotonic()
        if delay > 0:
            time.sleep(delay)
        times.append(time.monotonic())
        data = capture({**params, "output_path": stem + _FRAME_SUFFIX.format(index) + suffix})
        frames.append(_read_frame(data.get("path")))
        if index == 0:
            first_data = data
            absolute_stem = _sheet_stem(data["path"], suffix)
    sheet_path = absolute_stem + suffix

    columns = math.ceil(math.sqrt(len(frames)))
    rows = math.ceil(len(frames) / columns)
    # A widget crop can change size between frames; the largest one sets the cell.
    frame_width = max(frame.width for frame in frames)
    frame_height = max(frame.height for frame in frames)
    cell_width = max(1, min(frame_width, (max_width - CELL_GAP * (columns - 1)) // columns))
    scale = cell_width / frame_width
    cell_height = max(1, round(frame_height * scale))

    sheet = Image.new(
        "RGB",
        (
            columns * cell_width + CELL_GAP * (columns - 1),
            rows * cell_height + CELL_GAP * (rows - 1),
        ),
        _GAP_COLOUR,
    )
    draw = ImageDraw.Draw(sheet)
    frame_times_ms = [round((moment - times[0]) * 1000) for moment in times]
    for index, frame in enumerate(frames):
        origin = (
            (index % columns) * (cell_width + CELL_GAP),
            (index // columns) * (cell_height + CELL_GAP),
        )
        size = (max(1, round(frame.width * scale)), max(1, round(frame.height * scale)))
        sheet.paste(frame.resize(size, Image.Resampling.LANCZOS), origin)
        _label(draw, origin, f"{index}: {frame_times_ms[index]} ms")
    _save(sheet, sheet_path)

    result = {key: value for key, value in first_data.items() if key not in _FRAME_ONLY_KEYS}
    result.update(
        {
            "path": sheet_path,
            "width": sheet.width,
            "height": sheet.height,
            "frame_count": len(frames),
            "columns": columns,
            "cell_width": cell_width,
            "cell_height": cell_height,
            "frame_times_ms": frame_times_ms,
            "frame_pattern": f"{absolute_stem}_frameNN{suffix}",
        }
    )
    return result


def _match_baseline(baseline: Image.Image, current: Image.Image, region: dict | None) -> Image.Image:
    """The part of ``baseline`` that shows what ``current`` shows."""
    if baseline.size == current.size:
        return baseline
    if region:
        left, top = region["x"], region["y"]
        right, bottom = left + region["width"], top + region["height"]
        if right <= baseline.width and bottom <= baseline.height:
            return baseline.crop((left, top, right, bottom))
    raise CaptureOptionError(
        f"compare_to is {baseline.width}x{baseline.height} but this capture is "
        f"{current.width}x{current.height}; capture both from the same viewport and crop"
    )


def _side_by_side(
    before: Image.Image, after: Image.Image, box: tuple[int, int, int, int], max_width: int
) -> tuple[Image.Image, int]:
    """``before`` and ``after`` next to each other with ``box`` outlined, and the width of each."""
    gap = CELL_GAP * 2
    cell_width = max(1, min(after.width, (max_width - gap) // 2))
    scale = cell_width / after.width
    cell_height = max(1, round(after.height * scale))
    picture = Image.new("RGB", (cell_width * 2 + gap, cell_height), _GAP_COLOUR)
    # Just outside the change, so the outline does not hide it.
    outline = (
        int(box[0] * scale) - 3,
        int(box[1] * scale) - 3,
        math.ceil(box[2] * scale) + 2,
        math.ceil(box[3] * scale) + 2,
    )
    for index, (label, image) in enumerate((("before", before), ("after", after))):
        cell = image.resize((cell_width, cell_height), Image.Resampling.LANCZOS)
        draw = ImageDraw.Draw(cell)
        draw.rectangle(outline, outline=_OUTLINE_COLOUR, width=2)
        _label(draw, (0, 0), label)
        picture.paste(cell, (index * (cell_width + gap), 0))
    return picture, cell_width


def capture_comparison(
    capture: Callable[[dict], dict], params: dict, options: CompareOptions, max_width: int
) -> dict:
    """Capture once and compare with the baseline; ``comparison_path`` is set only for a change."""
    if not _requested_output_path(params):
        params = {**params, "output_path": _new_output_path("cortex")}
    data = capture(params)
    current = _read_frame(data.get("path"))
    region = data.get("region")
    baseline = _match_baseline(options.baseline, current, region)

    bands = ImageChops.difference(baseline, current).split()
    strongest = ImageChops.lighter(ImageChops.lighter(bands[0], bands[1]), bands[2])
    mask = strongest.point(lambda value: 255 if value > options.tolerance else 0)
    box = mask.getbbox()

    result = {**data, "compare_to": options.compare_to, "changed": box is not None}
    if box is None:
        return result

    picture, cell_width = _side_by_side(baseline, current, box, max_width)
    path = data["path"]
    stem = path[: -len(".png")] if path.lower().endswith(".png") else path
    comparison_path = f"{stem}_compare.png"
    _save(picture, comparison_path)
    left, top = (region["x"], region["y"]) if region else (0, 0)
    result.update(
        {
            "changed_region": {
                "x": left + box[0],
                "y": top + box[1],
                "width": box[2] - box[0],
                "height": box[3] - box[1],
            },
            # Six places: one changed pixel of a large viewport must not read as 0.
            "changed_ratio": round(mask.histogram()[255] / (mask.width * mask.height), 6),
            "comparison_path": comparison_path,
            "cell_width": cell_width,
        }
    )
    return result
