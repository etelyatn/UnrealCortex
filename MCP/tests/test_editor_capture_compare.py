"""Issue #531: compare a capture_screenshot with an earlier one.

"Unchanged" costs no image; a change costs one side-by-side picture and the changed rectangle in
viewport pixels.
"""

from __future__ import annotations

from pathlib import Path

import pytest
from PIL import Image, ImageChops, ImageDraw

from test_editor_capture_sheet import _call, _FakeEditor, _split

_GREY = (100, 100, 100)


def _scene(*boxes, size=(400, 200)) -> Image.Image:
    image = Image.new("RGB", size, _GREY)
    draw = ImageDraw.Draw(image)
    for left, top, width, height, colour in boxes:
        draw.rectangle((left, top, left + width - 1, top + height - 1), fill=colour)
    return image


def _baseline(tmp_path: Path, image: Image.Image | None = None) -> str:
    path = tmp_path / "before.png"
    (image or _scene()).save(path, format="PNG")
    return str(path)


def test_an_identical_capture_answers_unchanged_with_no_image(tmp_path):
    before = _baseline(tmp_path)
    editor = _FakeEditor(tmp_path, [_scene()])

    result = _call(editor, {"compare_to": before, "source": "pie"})

    payload, images = _split(result)
    assert result.isError is False
    assert payload["changed"] is False
    assert not images
    assert "comparison_path" not in payload and "changed_region" not in payload
    assert payload["compare_to"] == before
    assert Path(payload["path"]).is_file()
    assert [sorted(call) for call in editor.calls] == [["output_path", "source"]]


def test_small_noise_everywhere_is_unchanged_and_tolerance_zero_reports_it(tmp_path):
    before = _baseline(tmp_path)
    noisy = ImageChops.add(_scene(), Image.new("RGB", (400, 200), (6, 6, 6)))

    quiet, images = _split(_call(_FakeEditor(tmp_path, [noisy]), {"compare_to": before}))
    strict, _ = _split(_call(_FakeEditor(tmp_path, [noisy]), {"compare_to": before, "tolerance": 0}))

    assert quiet["changed"] is False and not images
    assert strict["changed"] is True
    assert strict["changed_region"] == {"x": 0, "y": 0, "width": 400, "height": 200}


def test_a_change_returns_its_rectangle_and_one_side_by_side_image(tmp_path):
    before = _baseline(tmp_path)
    after = _scene((40, 50, 30, 20, (250, 0, 0)))

    payload, images = _split(_call(_FakeEditor(tmp_path, [after]), {"compare_to": before}))

    assert payload["changed"] is True
    assert payload["changed_region"] == {"x": 40, "y": 50, "width": 30, "height": 20}
    assert payload["changed_ratio"] == pytest.approx(600 / 80000, abs=1e-4)
    assert len(images) == 1
    side_by_side = images[0]
    half = payload["cell_width"]
    gap = side_by_side.width - 2 * half
    assert half == 400 and gap > 0
    assert side_by_side.getpixel((55, 60)) == _GREY  # before, on the left
    assert side_by_side.getpixel((half + gap + 55, 60)) == (250, 0, 0)  # after, on the right
    assert Path(payload["comparison_path"]).is_file()
    assert "inline_scale" not in payload
    # The new capture itself is untouched, so it can be the next baseline.
    with Image.open(payload["path"]) as current:
        assert ImageChops.difference(current.convert("RGB"), after).getbbox() is None


def test_the_comparison_is_fitted_to_max_width(tmp_path):
    before = _baseline(tmp_path, _scene(size=(1200, 700)))
    after = _scene((0, 0, 100, 100, (0, 0, 0)), size=(1200, 700))

    payload, images = _split(
        _call(_FakeEditor(tmp_path, [after]), {"compare_to": before, "max_width": 600})
    )

    assert images[0].width <= 600
    assert payload["changed_region"] == {"x": 0, "y": 0, "width": 100, "height": 100}


def test_inline_false_reports_the_change_with_the_comparison_on_disk(tmp_path):
    before = _baseline(tmp_path)
    after = _scene((0, 0, 30, 30, (0, 0, 0)))

    payload, images = _split(
        _call(_FakeEditor(tmp_path, [after]), {"compare_to": before, "inline": False})
    )

    assert payload["changed"] is True and not images
    assert Path(payload["comparison_path"]).is_file()


@pytest.mark.parametrize("baseline_is_cropped", [True, False])
def test_a_region_capture_compares_that_region_only(tmp_path, baseline_is_cropped):
    region = {"x": 100, "y": 50, "width": 200, "height": 100}
    # The full baseline also differs far outside the region; that must not count.
    full = _scene((0, 0, 20, 20, (0, 0, 0)))
    stored = full.crop((100, 50, 300, 150)) if baseline_is_cropped else full
    before = _baseline(tmp_path, stored)
    current = _scene((10, 20, 30, 40, (0, 250, 0)), size=(200, 100))
    editor = _FakeEditor(tmp_path, [current], region=region)

    payload, _ = _split(_call(editor, {"compare_to": before, "region": region}))

    assert payload["changed"] is True
    assert payload["changed_region"] == {"x": 110, "y": 70, "width": 30, "height": 40}


def test_captures_of_different_sizes_are_refused(tmp_path):
    before = _baseline(tmp_path, _scene(size=(300, 200)))

    result = _call(_FakeEditor(tmp_path, [_scene()]), {"compare_to": before})

    payload, images = _split(result)
    assert result.isError is True
    assert payload["_error"] == "INVALID_FIELD"
    assert "300x200" in payload["_message"] and "400x200" in payload["_message"]
    assert not images


def test_the_baseline_is_read_before_the_capture_overwrites_it(tmp_path):
    before = _baseline(tmp_path)
    after = _scene((0, 0, 30, 30, (0, 0, 0)))

    payload, _ = _split(
        _call(_FakeEditor(tmp_path, [after]), {"compare_to": before, "output_path": before})
    )

    assert payload["changed"] is True
    assert payload["path"] == before


@pytest.mark.parametrize(
    "extra",
    [
        {"compare_to": "relative/before.png"},
        {"compare_to": 5},
        {"compare_to": "MISSING"},
        {"compare_to": "BASELINE", "tolerance": -1},
        {"compare_to": "BASELINE", "tolerance": 256},
        {"compare_to": "BASELINE", "tolerance": True},
        {"tolerance": 10},
    ],
)
def test_invalid_compare_options_are_refused_before_capture(tmp_path, extra):
    before = _baseline(tmp_path)
    params = dict(extra)
    if params.get("compare_to") == "BASELINE":
        params["compare_to"] = before
    if params.get("compare_to") == "MISSING":
        params["compare_to"] = str(tmp_path / "gone.png")
    editor = _FakeEditor(tmp_path)

    result = _call(editor, params)

    payload, images = _split(result)
    assert result.isError is True
    assert payload["_error"] == "INVALID_FIELD"
    assert not images
    assert editor.calls == []


@pytest.mark.parametrize("output_path", [None, False, 0, [], 5])
def test_a_non_string_output_path_is_refused_before_capture(tmp_path, output_path):
    editor = _FakeEditor(tmp_path)

    result = _call(editor, {"compare_to": _baseline(tmp_path), "output_path": output_path})

    payload, _ = _split(result)
    assert result.isError is True
    assert payload["_error"] == "INVALID_FIELD"
    assert editor.calls == []


def test_a_one_pixel_change_has_a_non_zero_ratio(tmp_path):
    before = _baseline(tmp_path, _scene(size=(1200, 700)))
    after = _scene((5, 5, 1, 1, (0, 0, 0)), size=(1200, 700))

    payload, _ = _split(_call(_FakeEditor(tmp_path, [after]), {"compare_to": before}))

    assert payload["changed"] is True
    assert payload["changed_ratio"] > 0
