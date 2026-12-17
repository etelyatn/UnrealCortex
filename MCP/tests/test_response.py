"""Tests for response size guard and auto-detection."""

import base64
import json
import time
from unittest.mock import MagicMock

import pytest

from cortex_mcp.pagination import PaginationCache, encode_cursor, decode_cursor
from cortex_mcp.response import compact_json, format_response, MAX_RESPONSE_CHARS
from cortex_mcp.tools.routers import make_router

# Truncation fixtures must exceed the budget in the representation actually emitted
# (compact JSON), not only in the padded pretty form.
_OVERSIZED_COUNT = 800


def _router_with_mock(domain: str = "data", response_data: dict | None = None):
    """Create a router with a mock connection for testing."""
    connection = MagicMock()
    if response_data is not None:
        connection.send_command.return_value = {"success": True, "data": response_data}
    return make_router(domain, connection, "test docs"), connection


def _make_large_list(key: str, count: int = _OVERSIZED_COUNT) -> dict:
    """Build a response that exceeds MAX_RESPONSE_CHARS."""
    return {key: [{"id": i, "name": f"Item_{i}", "path": f"/Game/Test/Asset_{i}"} for i in range(count)]}


class TestCompactRepresentation:
    """The public body and every budget calculation use one compact representation."""

    def test_compact_json_uses_separators_and_never_escapes_ascii(self):
        assert compact_json({"a": 1, "b": [True, None], "u": "caf\u00e9 \u7de8"}) == (
            '{"a":1,"b":[true,null],"u":"caf\u00e9 \u7de8"}'
        )

    def test_format_response_emits_single_line_compact_json(self):
        data = {"items": [1, 2, 3], "count": 3}

        text = format_response(data, "test")

        assert "\n" not in text
        assert ", " not in text and ": " not in text
        assert json.loads(text) == data

    def test_budget_is_measured_in_compact_characters(self):
        """A payload that fits the budget compactly is never truncated for padding alone."""
        data = _make_large_list("blueprints", 500)
        assert len(compact_json(data)) <= MAX_RESPONSE_CHARS

        result = json.loads(format_response(data, "test"))

        assert "_truncated" not in result
        assert len(result["blueprints"]) == 500


class TestAutoDetectTruncation:
    """Phase 1: auto-detect truncatable arrays."""

    def test_unknown_array_key_is_truncated(self):
        """Array keys NOT in the old allowlist must still be truncated."""
        data = _make_large_list("blueprints", _OVERSIZED_COUNT)
        result = json.loads(format_response(data, "test"))

        assert "_truncated" in result
        assert result["_truncated"]["original_count"] == _OVERSIZED_COUNT
        assert len(result["blueprints"]) == result["_truncated"]["returned_count"]
        assert len(compact_json(result)) <= MAX_RESPONSE_CHARS

    def test_known_array_key_still_works(self):
        """Previously allowlisted keys like 'rows' must still be truncated."""
        data = _make_large_list("rows", _OVERSIZED_COUNT)
        result = json.loads(format_response(data, "test"))

        assert "_truncated" in result
        assert result["_truncated"]["original_count"] == _OVERSIZED_COUNT

    def test_small_list_not_truncated(self):
        """Lists with fewer than 10 items must NOT be truncated even if response is large."""
        # Build a response that's large due to non-list data, with a small list
        data = {
            "details": "x" * 50_000,
            "items": [{"id": i} for i in range(5)],
        }
        result = json.loads(format_response(data, "test"))

        # Should hit the RESPONSE_TOO_LARGE error since the small list isn't truncatable
        assert result.get("_error") == "RESPONSE_TOO_LARGE"

    def test_multiple_large_lists_truncates_largest(self):
        """When multiple lists qualify, the largest one is truncated."""
        data = {
            "small_list": [{"id": i} for i in range(15)],
            "big_list": [{"id": i, "name": f"Item_{i}", "path": f"/Game/Test/Asset_{i}"} for i in range(_OVERSIZED_COUNT)],
        }
        result = json.loads(format_response(data, "test"))

        assert "_truncated" in result
        assert result["_truncated"]["original_count"] == _OVERSIZED_COUNT
        # big_list was truncated, small_list untouched
        assert len(result["small_list"]) == 15

    def test_no_lists_returns_error(self):
        """Response with no lists returns RESPONSE_TOO_LARGE error."""
        data = {"huge_string": "x" * 50_000}
        result = json.loads(format_response(data, "test"))

        assert result["_error"] == "RESPONSE_TOO_LARGE"

    def test_small_response_passes_through(self):
        """Responses under 40KB are returned unchanged."""
        data = {"items": [1, 2, 3], "count": 3}
        result = json.loads(format_response(data, "test"))

        assert result == data



class TestCursorEncoding:
    """Cursor encode/decode round-trip."""

    def test_encode_decode_round_trip(self):
        cursor = encode_cursor("abc123", offset=50, limit=50)
        decoded = decode_cursor(cursor)

        assert decoded["key"] == "abc123"
        assert decoded["offset"] == 50
        assert decoded["limit"] == 50

    def test_decode_malformed_base64_raises(self):
        with pytest.raises(ValueError, match="INVALID_CURSOR"):
            decode_cursor("not-valid-base64!!!")

    def test_decode_invalid_json_raises(self):
        bad = base64.b64encode(b"not json").decode()
        with pytest.raises(ValueError, match="INVALID_CURSOR"):
            decode_cursor(bad)

    def test_decode_missing_fields_raises(self):
        bad = base64.b64encode(json.dumps({"key": "x"}).encode()).decode()
        with pytest.raises(ValueError, match="INVALID_CURSOR"):
            decode_cursor(bad)


class TestPaginationCache:
    """Cache storage, retrieval, eviction, TTL."""

    def test_store_and_retrieve_first_page(self):
        cache = PaginationCache(max_entries=5, ttl_seconds=60)
        full_list = [{"id": i} for i in range(100)]
        response_template = {"count": 100}

        key = cache.store("data.list_datatables", {}, "rows", full_list, response_template)
        page, meta = cache.get_page(key, offset=0, limit=20)

        assert len(page) == 20
        assert page[0] == {"id": 0}
        assert meta["total"] == 100
        assert meta["returned"] == 20
        assert meta["has_more"] is True
        assert meta["next_cursor"] is not None

    def test_retrieve_last_page(self):
        cache = PaginationCache(max_entries=5, ttl_seconds=60)
        full_list = [{"id": i} for i in range(100)]

        key = cache.store("data.list", {}, "rows", full_list, {})
        page, meta = cache.get_page(key, offset=90, limit=20)

        assert len(page) == 10
        assert meta["returned"] == 10
        assert meta["has_more"] is False
        assert meta["next_cursor"] is None

    def test_expired_entry_raises(self):
        cache = PaginationCache(max_entries=5, ttl_seconds=0.01)
        full_list = [{"id": i} for i in range(10)]

        key = cache.store("cmd", {}, "items", full_list, {})
        time.sleep(0.05)

        with pytest.raises(KeyError, match="CURSOR_EXPIRED"):
            cache.get_page(key, offset=0, limit=5)

    def test_missing_key_raises(self):
        cache = PaginationCache(max_entries=5, ttl_seconds=60)

        with pytest.raises(KeyError, match="CURSOR_EXPIRED"):
            cache.get_page("nonexistent", offset=0, limit=5)

    def test_lru_eviction(self):
        cache = PaginationCache(max_entries=2, ttl_seconds=60)

        key1 = cache.store("cmd1", {}, "a", [1, 2, 3], {})
        key2 = cache.store("cmd2", {}, "b", [4, 5, 6], {})
        key3 = cache.store("cmd3", {}, "c", [7, 8, 9], {})

        # key1 was evicted (LRU, oldest)
        with pytest.raises(KeyError, match="CURSOR_EXPIRED"):
            cache.get_page(key1, offset=0, limit=2)

        # key2 and key3 still available
        page2, _ = cache.get_page(key2, offset=0, limit=2)
        assert page2 == [4, 5]

    def test_identical_requests_get_distinct_snapshots(self):
        cache = PaginationCache(max_entries=5, ttl_seconds=60)

        key1 = cache.store("data.list", {"type": "Blueprint"}, "items", [1, 2], {})
        key2 = cache.store("data.list", {"type": "Blueprint"}, "items", [3, 4], {})

        assert key1 != key2
        assert cache.get_page(key1, offset=0, limit=10)[0] == [1, 2]
        assert cache.get_page(key2, offset=0, limit=10)[0] == [3, 4]
        assert cache.snapshot_id(key2) > cache.snapshot_id(key1)

    def test_cache_key_excludes_limit_and_cursor(self):
        cache = PaginationCache(max_entries=5, ttl_seconds=60)

        key1 = cache.store("data.list", {"type": "BP"}, "items", [1], {})
        key2 = cache.store("data.list", {"type": "BP", "limit": 50, "cursor": "abc"}, "items", [2], {})

        assert key1.rsplit("-", 1)[0] == key2.rsplit("-", 1)[0]

    def test_rebuild_response(self):
        cache = PaginationCache(max_entries=5, ttl_seconds=60)
        template = {"domain": "data", "command": "list"}
        full_list = [{"id": i} for i in range(50)]

        key = cache.store("data.list", {}, "rows", full_list, template)
        page, meta = cache.get_page(key, offset=0, limit=10)

        response = cache.rebuild_response(key, page, meta)
        assert response["domain"] == "data"
        assert response["command"] == "list"
        assert len(response["rows"]) == 10
        assert response["_pagination"] == meta


@pytest.fixture(autouse=True)
def _clear_pagination_cache():
    """Clear the module-level pagination cache before each test."""
    from cortex_mcp.tools import routers
    routers._pagination_cache.clear()
    yield
    routers._pagination_cache.clear()


class TestRouterPagination:
    """Phase 2B: routers extract limit/cursor and route through pagination."""

    def test_limit_returns_paginated_first_page(self):
        """Passing limit returns a paginated first page from the owner's primary array."""
        items = [{"id": i} for i in range(100)]
        router, conn = _router_with_mock(response_data={"datatables": items, "count": 100})

        result = json.loads(router("list_datatables", {"limit": 20}))

        assert "_pagination" in result
        assert result["_pagination"]["total"] == 100
        assert result["_pagination"]["returned"] == 20
        assert result["_pagination"]["has_more"] is True
        assert len(result["datatables"]) == 20
        # limit/cursor should NOT be passed to C++
        call_params = conn.send_command.call_args[0][1]
        assert "limit" not in call_params
        assert "cursor" not in call_params

    def test_cursor_returns_next_page(self):
        """Passing cursor from first page returns the second page."""
        items = [{"id": i} for i in range(100)]
        router, conn = _router_with_mock(response_data={"datatables": items, "count": 100})

        # First page
        page1 = json.loads(router("list_datatables", {"limit": 30}))
        cursor = page1["_pagination"]["next_cursor"]

        # Second page — uses cursor, C++ is NOT called again
        conn.send_command.reset_mock()
        page2 = json.loads(router("list_datatables", {"cursor": cursor}))

        conn.send_command.assert_not_called()
        assert page2["_pagination"]["returned"] == 30
        assert page2["datatables"][0]["id"] == 30

    def test_last_page_has_no_cursor(self):
        """Last page has has_more=false and next_cursor=null."""
        items = [{"id": i} for i in range(25)]
        router, conn = _router_with_mock(response_data={"datatables": items})

        page1 = json.loads(router("list_datatables", {"limit": 20}))
        cursor = page1["_pagination"]["next_cursor"]
        page2 = json.loads(router("list_datatables", {"cursor": cursor}))

        assert page2["_pagination"]["has_more"] is False
        assert page2["_pagination"]["next_cursor"] is None
        assert len(page2["datatables"]) == 5

    def test_expired_cursor_returns_error(self):
        """A live cursor whose snapshot is gone returns CURSOR_EXPIRED."""
        from cortex_mcp.tools import routers as routers_module

        items = [{"id": i} for i in range(25)]
        router, _ = _router_with_mock(response_data={"datatables": items})
        page1 = json.loads(router("list_datatables", {"limit": 10}))
        cursor = page1["_pagination"]["next_cursor"]

        routers_module._pagination_cache.clear()
        result = json.loads(router("list_datatables", {"cursor": cursor}))

        assert result["_error"] == "CURSOR_EXPIRED"

    def test_malformed_cursor_returns_error(self):
        """Bad base64 cursor returns INVALID_CURSOR."""
        router, _ = _router_with_mock()

        result = json.loads(router("list", {"cursor": "!!!bad!!!"}))

        assert result["_error"] == "INVALID_CURSOR"

    def test_limit_zero_returns_error(self):
        """limit=0 is rejected."""
        router, _ = _router_with_mock()

        result = json.loads(router("list", {"limit": 0}))

        assert result["_error"] == "INVALID_LIMIT"

    def test_limit_negative_returns_error(self):
        """limit=-1 is rejected."""
        router, _ = _router_with_mock()

        result = json.loads(router("list", {"limit": -1}))

        assert result["_error"] == "INVALID_LIMIT"

    def test_limit_over_200_returns_error(self):
        """limit=999 is rejected."""
        router, _ = _router_with_mock()

        result = json.loads(router("list", {"limit": 999}))

        assert result["_error"] == "INVALID_LIMIT"

    def test_no_limit_no_pagination(self):
        """Without limit, response is returned normally (no pagination metadata)."""
        items = [{"id": i} for i in range(10)]
        router, _ = _router_with_mock(response_data={"rows": items})

        result = json.loads(router("list", {}))

        assert "_pagination" not in result
        assert result["rows"] == items

    def test_limit_on_non_list_response_ignored(self):
        """limit on a command with no qualifying array is a no-op."""
        router, _ = _router_with_mock(response_data={"saved": True, "path": "/Game/Test"})

        result = json.loads(router("save", {"asset_path": "/Game/Test", "limit": 50}))

        assert result["saved"] is True
        assert "_pagination" not in result


class TestPaginationEdgeCases:
    """Edge cases and interaction between explicit pages and the size guard."""

    def test_cursor_without_limit_uses_embedded_limit(self):
        """cursor without limit in the request still works — limit is in the cursor."""
        items = [{"id": i} for i in range(100)]
        router, conn = _router_with_mock(response_data={"datatables": items})

        page1 = json.loads(router("list_datatables", {"limit": 25}))
        cursor = page1["_pagination"]["next_cursor"]

        conn.send_command.reset_mock()
        page2 = json.loads(router("list_datatables", {"cursor": cursor}))

        assert page2["_pagination"]["returned"] == 25
        assert page2["datatables"][0]["id"] == 25

    def test_limit_string_coerced_to_int(self):
        """limit passed as string '50' should work."""
        items = [{"id": i} for i in range(100)]
        router, _ = _router_with_mock(response_data={"datatables": items})

        result = json.loads(router("list_datatables", {"limit": "50"}))

        assert "_pagination" in result
        assert result["_pagination"]["returned"] == 50

    def test_pagination_metadata_no_count_field(self):
        """Paginated responses use _pagination.total, not a top-level count field."""
        items = [{"id": i} for i in range(100)]
        router, _ = _router_with_mock(response_data={"datatables": items, "count": 100})

        result = json.loads(router("list_datatables", {"limit": 10}))

        # count from template is preserved, _pagination.total is canonical
        assert result.get("count") == 100
        assert result["_pagination"]["total"] == 100

    def test_lru_promotion_protects_accessed_entry(self):
        """Reading an entry promotes it — the least recently ACCESSED is evicted, not oldest inserted."""
        cache = PaginationCache(max_entries=2, ttl_seconds=60)

        key1 = cache.store("cmd1", {}, "a", [1, 2, 3], {})
        key2 = cache.store("cmd2", {}, "b", [4, 5, 6], {})

        # Access key1 — this promotes it to most recently used
        cache.get_page(key1, offset=0, limit=2)

        # Insert key3 — key2 (least recently accessed) should be evicted
        key3 = cache.store("cmd3", {}, "c", [7, 8, 9], {})

        # key2 was evicted
        with pytest.raises(KeyError, match="CURSOR_EXPIRED"):
            cache.get_page(key2, offset=0, limit=2)

        # key1 and key3 are still available
        page1, _ = cache.get_page(key1, offset=0, limit=2)
        assert page1 == [1, 2]

    def test_cursor_past_end_of_list_returns_empty_page(self):
        """A cursor pointing past the end returns an empty page with has_more=False."""
        cache = PaginationCache(max_entries=5, ttl_seconds=60)
        full_list = [{"id": i} for i in range(10)]

        key = cache.store("data.list", {}, "rows", full_list, {})
        # offset >= total → empty slice
        page, meta = cache.get_page(key, offset=10, limit=5)

        assert page == []
        assert meta["returned"] == 0
        assert meta["total"] == 10
        assert meta["has_more"] is False
        assert meta["next_cursor"] is None


class TestMutationResponseBounds:
    """Bounded responses for mutations preserve essential outcomes and truncate remaining_bindings."""

    def test_essential_outcomes_preserved_above_40k(self):
        data = {
            "asset_path": "/Game/UI/WBP_EmailList",
            "animation_name": "appearance",
            "dry_run": False,
            "changed": True,
            "save_attempted": True,
            "saved": True,
            "fingerprint": {"domain_signature": {"digest": "abc"}},
            "matched_selector": {"binding_guid": "{123}", "widget_name": "Icon"},
            "before": {"umg_binding_count": 50},
            "after": {"umg_binding_count": 49},
            "scene_data_removed": True,
            "remaining_bindings": [
                {"index": i, "widget_name": f"Widget_{i}_" + "x" * 1000}
                for i in range(50)
            ],
            "_remaining_bindings_truncated": False,
            "_remaining_bindings_total": 49,
            "save_error": None,
        }
        formatted = format_response(data, "umg_cmd")
        assert len(formatted) <= MAX_RESPONSE_CHARS
        res = json.loads(formatted)
        assert res.get("_error") != "RESPONSE_TOO_LARGE"
        assert res["changed"] is True
        assert res["saved"] is True
        assert res["_remaining_bindings_truncated"] is True
        assert res["_remaining_bindings_total"] == 49
        assert "umg.list_animation_bindings" in (
            res.get("_suggestion", "") + res.get("_remaining_bindings_instructions", "")
        )

    def test_fewer_than_ten_large_entries_truncates_list_instead_of_generic_error(self):
        data = {
            "changed": True,
            "dry_run": False,
            "save_attempted": True,
            "saved": True,
            "remaining_bindings": [
                {"index": i, "data": "x" * 20_000}
                for i in range(3)
            ],
            "_remaining_bindings_truncated": False,
            "_remaining_bindings_total": 3,
        }
        formatted = format_response(data, "umg_cmd")
        assert len(formatted) <= MAX_RESPONSE_CHARS
        res = json.loads(formatted)
        assert res.get("_error") != "RESPONSE_TOO_LARGE"
        assert res["changed"] is True
        assert res["_remaining_bindings_truncated"] is True
        assert res["_remaining_bindings_total"] == 3
        assert len(res["remaining_bindings"]) < 3

    def test_pagination_reconciled_with_array_truncation(self):
        """When an array with pagination metadata is truncated, pagination is reconciled (UC-4)."""
        # 50 large bindings exceeding 40k limit
        total_items = 50
        bindings = [
            {"index": i, "selector": f"selector_{i}", "details": "d" * 2000}
            for i in range(total_items)
        ]
        data = {
            "asset_path": "/Game/UI/WBP_Test",
            "animation_name": "appearance",
            "bindings": bindings,
            "pagination": {
                "total": total_items,
                "offset": 0,
                "limit": total_items,
                "returned": total_items,
                "next_offset": None,
                "is_complete": True,
            },
        }

        formatted = format_response(data, "umg_cmd")
        assert len(formatted) <= MAX_RESPONSE_CHARS
        res = json.loads(formatted)
        returned_count = len(res["bindings"])
        assert returned_count < total_items
        p = res["pagination"]
        assert p["returned"] == returned_count
        assert p["next_offset"] == returned_count
        assert p["is_complete"] is False

    def test_iterating_next_offset_retrieves_all_selectors_under_limit(self):
        """Simulate paginating through all records using next_offset under 40k limit (UC-4)."""
        total_items = 50
        all_items = [
            {"index": i, "selector": f"sel_{i}", "payload": "x" * 1500}
            for i in range(total_items)
        ]

        retrieved_selectors = []
        offset = 0

        while offset is not None and offset < total_items:
            page_slice = all_items[offset:]
            raw_page = {
                "bindings": page_slice,
                "pagination": {
                    "total": total_items,
                    "offset": offset,
                    "limit": len(page_slice),
                    "returned": len(page_slice),
                    "next_offset": None,
                    "is_complete": True,
                },
            }
            formatted = format_response(raw_page, "umg_cmd")
            assert len(formatted) <= MAX_RESPONSE_CHARS
            res = json.loads(formatted)
            for item in res["bindings"]:
                retrieved_selectors.append(item["selector"])
            offset = res["pagination"]["next_offset"]

        assert len(retrieved_selectors) == total_items
        assert retrieved_selectors == [f"sel_{i}" for i in range(total_items)]

    def test_diagnostics_dominant_response_preserves_bindings_and_binding_pagination(self):
        """When diagnostics is the largest array, truncating diagnostics must not corrupt binding pagination (UC-4)."""
        bindings = [
            {
                "binding_guid": f"{{{i:08x}-0000-0000-0000-000000000000}}",
                "widget_name": f"Widget_{i}",
                "slot_widget_name": "",
                "is_root_widget": False,
                "tracks": [{"track_name": "PropertyTrack", "section_count": 1}],
            }
            for i in range(10)
        ]
        diagnostics = [f"Diagnostic message {i}: detailed warning about property or track layout" * 5 for i in range(600)]
        data = {
            "asset_path": "/Game/UI/WBP_Test",
            "animation_name": "appearance",
            "bindings": bindings,
            "diagnostics": diagnostics,
            "pagination": {
                "total": 10,
                "offset": 0,
                "limit": 10,
                "returned": 10,
                "next_offset": None,
                "is_complete": True,
            },
        }
        formatted = format_response(data, "umg_cmd")
        assert len(formatted) <= MAX_RESPONSE_CHARS
        res = json.loads(formatted)
        # All 10 bindings should be preserved
        assert len(res["bindings"]) == 10
        # Pagination must belong to bindings, NOT diagnostics!
        p = res["pagination"]
        assert p["returned"] == 10
        assert p["total"] == 10
        assert p["is_complete"] is True
        # Diagnostics should be truncated with separate metadata
        assert len(res["diagnostics"]) < 600
        assert res.get("_diagnostics_truncated") is True or "_diagnostics" in str(res)

    def test_single_oversized_binding_bounds_nested_tracks_and_retains_selector(self):
        """A single binding with 250 track summaries must bound nested tracks so the selector is retrievable (UC-4)."""
        tracks = [
            {"track_name": f"Track_{i}", "property_name": f"Property_{i}", "data": "x" * 200}
            for i in range(250)
        ]
        binding = {
            "binding_guid": "{11111111-2222-3333-4444-555555555555}",
            "widget_name": "OversizedWidget",
            "slot_widget_name": "",
            "is_root_widget": False,
            "tracks": tracks,
        }
        data = {
            "asset_path": "/Game/UI/WBP_Test",
            "animation_name": "appearance",
            "bindings": [binding],
            "pagination": {
                "total": 1,
                "offset": 0,
                "limit": 1,
                "returned": 1,
                "next_offset": None,
                "is_complete": True,
            },
        }
        formatted = format_response(data, "umg_cmd")
        assert len(formatted) <= MAX_RESPONSE_CHARS
        res = json.loads(formatted)
        assert res.get("_error") != "RESPONSE_TOO_LARGE"
        assert len(res["bindings"]) == 1
        ret_b = res["bindings"][0]
        # Canonical selector fields must be present and intact
        assert ret_b["binding_guid"] == "{11111111-2222-3333-4444-555555555555}"
        assert ret_b["widget_name"] == "OversizedWidget"
        assert ret_b["slot_widget_name"] == ""
        assert ret_b["is_root_widget"] is False
        # Tracks must be bounded/truncated
        assert len(ret_b["tracks"]) < 250
        assert ret_b.get("_tracks_truncated") is True or "_tracks" in str(ret_b)

    def test_ten_individually_oversized_bindings_make_forward_progress(self):
        """Ten individually oversized bindings must bound nested details and make forward progress (UC-4)."""
        bindings = [
            {
                "binding_guid": f"{{{i:08x}-0000-0000-0000-000000000000}}",
                "widget_name": f"Widget_{i}",
                "slot_widget_name": "",
                "is_root_widget": False,
                "tracks": [
                    {"track_name": f"Track_{t}", "property_name": f"Prop_{t}", "data": "x" * 200}
                    for t in range(50)
                ],
            }
            for i in range(10)
        ]
        data = {
            "asset_path": "/Game/UI/WBP_Test",
            "animation_name": "appearance",
            "bindings": bindings,
            "pagination": {
                "total": 10,
                "offset": 0,
                "limit": 10,
                "returned": 10,
                "next_offset": None,
                "is_complete": True,
            },
        }
        formatted = format_response(data, "umg_cmd")
        assert len(formatted) <= MAX_RESPONSE_CHARS
        res = json.loads(formatted)
        assert res.get("_error") != "RESPONSE_TOO_LARGE"
        assert len(res["bindings"]) > 0
        p = res["pagination"]
        assert p["returned"] == len(res["bindings"])
        assert p["returned"] > 0
        if not p["is_complete"]:
            assert p["next_offset"] == p["returned"]
            assert p["next_offset"] > 0


class TestMaterialInputStateResponsePolicy:
    """Oversized material reads must refuse, not silently shorten state or topology."""

    def test_material_get_material_oversized_property_read_refuses_without_shortening(self):
        root_input = {
            "input": "OpacityMask", "connected": False, "source_node": None,
            "output_index": 0, "mask": 0, "mask_r": 0, "mask_g": 0, "mask_b": 0, "mask_a": 0,
            "supports_constant": True, "inline_constant_allowed": True,
            "use_constant": True, "constant": 1.0,
        }
        # EditorOnlyData.ParameterGroupData is a real reflected array leaf (one selected path,
        # no array-index grammar): over budget as unique FParameterGroupData records.
        group_records = [
            {"GroupName": f"ParameterGroup_{index:04d}", "GroupSortPriority": index}
            for index in range(1200)
        ]
        data = {
            "asset_path": "/Game/Materials/M_InputState",
            "properties": {"EditorOnlyData.ParameterGroupData": group_records},
            "root_inputs": [root_input],
        }
        router, _ = _router_with_mock("material", data)
        payload = json.loads(router("get_material", {
            "asset_path": data["asset_path"], "include_input_state": True,
            "properties": ["EditorOnlyData.ParameterGroupData"],
        }))
        assert payload["_error"] == "RESPONSE_TOO_LARGE"
        assert payload["reader_complete"] is False
        assert "root_inputs" not in payload
        assert "properties" not in payload
        assert "_truncated" not in payload
        assert payload["asset_path"] == data["asset_path"]
        assert "properties" in payload["_suggestion"]
        assert "include_input_state" in payload["_suggestion"]
        assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS

    def test_material_list_connections_oversized_topology_refuses(self):
        connections = [
            {
                "source_node": f"MaterialExpressionMultiply_{index}",
                "source_output": 0,
                "target_node": f"MaterialExpressionAdd_{index + 1}",
                "target_input": "A",
            }
            for index in range(400)
        ]
        router, _ = _router_with_mock("material", {"connections": connections, "count": 400})
        payload = json.loads(router("list_connections", {
            "asset_path": "/Game/Materials/M_InputState", "include_input_state": False,
        }))
        assert payload["_error"] == "RESPONSE_TOO_LARGE"
        assert payload["reader_complete"] is False
        assert "connections" not in payload
        assert "_truncated" not in payload
        assert payload["count"] == 400
        assert payload["asset_path"] == "/Game/Materials/M_InputState"
        assert "get_material" in payload["_suggestion"]
        assert "paginate" not in payload["_suggestion"].lower()
        assert "limit" not in payload["_suggestion"].lower()
        assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS


class TestAnalyzeForMigrationResponsePolicy:
    """Oversized migration analysis refuses naming 'sections'; unfiltered node search pages fully."""

    def test_analyze_for_migration_oversized_refuses_with_sections_suggestion(self):
        data = {
            "name": "BP_Huge",
            "asset_path": "/Game/BP_Huge",
            "type": "Actor",
            "variables": [{"name": f"Var_{i}", "type": "float", "default_value": "0"} for i in range(1500)],
        }
        router, _ = _router_with_mock("blueprint", data)
        payload = json.loads(router("analyze_for_migration", {"asset_path": "/Game/BP_Huge"}))
        assert payload["_error"] == "RESPONSE_TOO_LARGE"
        assert payload["reader_complete"] is False
        assert "variables" not in payload
        assert "_truncated" not in payload
        assert "'sections'" in payload["_suggestion"]
        assert payload["asset_path"] == "/Game/BP_Huge"
        assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS

    def test_analyze_for_migration_within_budget_is_untouched(self):
        data = {"name": "BP_Small", "asset_path": "/Game/BP_Small", "variables": [{"name": "A"}]}
        router, _ = _router_with_mock("blueprint", data)
        payload = json.loads(router("analyze_for_migration", {
            "asset_path": "/Game/BP_Small", "sections": ["variables"],
        }))
        assert payload["variables"] == [{"name": "A"}]
        assert "_error" not in payload

    def test_graph_metrics_oversized_refuses_with_summary_suggestion(self):
        data = {
            "asset_path": "/Game/BP_HugeLogic",
            "has_tick": False,
            "totals": {"functional_nodes": 1500, "unreachable_nodes": 0, "ghost_entries": 0, "entries": 1500},
            "entries": [
                {"graph": "EventGraph", "name": f"Entry_{i}", "kind": "custom_event", "node_id": f"N_{i}",
                 "live": True, "functional_nodes": 1, "conditionals": 0, "variable_gets": 0, "max_getter_fanout": 0}
                for i in range(1500)
            ],
        }
        router, _ = _router_with_mock("blueprint", data)
        payload = json.loads(router("graph_metrics", {"asset_path": "/Game/BP_HugeLogic"}))
        assert payload["_error"] == "RESPONSE_TOO_LARGE"
        assert payload["reader_complete"] is False
        assert "entries" not in payload
        assert "_truncated" not in payload
        assert "complexity_metrics" in payload["_suggestion"]
        assert payload["asset_path"] == "/Game/BP_HugeLogic"
        assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS

    def test_get_subgraph_oversized_refusal_names_out_path(self):
        nodes = [{"node_id": f"K2Node_{i}", "title": "N" * 400} for i in range(300)]
        data = {"asset_path": "/Game/BP_HugeGraph", "graph_name": "EventGraph", "nodes": nodes, "node_count": 300}
        router, _ = _router_with_mock("graph", data)
        payload = json.loads(router("get_subgraph", {"asset_path": "/Game/BP_HugeGraph", "graph_name": "EventGraph"}))
        assert payload["_error"] == "RESPONSE_TOO_LARGE"
        assert payload["reader_complete"] is False
        assert "nodes" not in payload
        assert "_truncated" not in payload
        assert "'out_path'" in payload["_suggestion"]
        assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS

    def test_unfiltered_search_nodes_pages_completely_via_limit_and_cursor(self):
        results = [
            {"node_id": f"node_{i}", "graph_name": "EventGraph", "title": "T" * 120}
            for i in range(900)
        ]
        assert len(compact_json({"results": results})) > MAX_RESPONSE_CHARS
        router, connection = _router_with_mock(
            "graph", {"results": results, "count": len(results), "asset_path": "/Game/BP_Big"}
        )

        seen: list[str] = []
        payload = json.loads(router("search_nodes", {"asset_path": "/Game/BP_Big", "limit": 100}))
        while True:
            assert "_error" not in payload
            assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS
            seen.extend(item["node_id"] for item in payload["results"])
            cursor = payload["_pagination"]["next_cursor"]
            if cursor is None:
                break
            payload = json.loads(router("search_nodes", {"cursor": cursor}))

        assert seen == [f"node_{i}" for i in range(900)]
        assert connection.send_command.call_count == 1

class TestUserTypeUpdateResponseBudget:
    """Oversized user type update outcomes stay delivered under the MCP budget."""

    @staticmethod
    def _oversized_update(command: str) -> dict:
        operations = [
            {
                "op": "remove",
                "name": "Active",
                "referencer_count": 100,
                "referencers_returned": 100,
                "referencers_truncated": False,
                "referencers": [
                    {
                        "asset_path": "/Game/Temp/DT_LargeReport.DT_LargeReport",
                        "kind": "datatable",
                        "category": "datatable_row",
                        "value": 1,
                        "row_name": f"Row_{i}_" + ("R" * 500),
                        "property": "State",
                    }
                    for i in range(100)
                ],
            }
        ]
        return {
            "asset_path": "/Game/Data/UDE_Large",
            "kind": "enum",
            "dry_run": False,
            "applied": True,
            "would_apply": False,
            "saved": True,
            "report_path": "Saved/CortexUserTypes/UDE_Large_abcd1234.json",
            "operations": operations,
            "affected_assets": [
                {"asset_path": "/Game/Temp/DT_LargeReport.DT_LargeReport", "kind": "datatable", "row_struct": False}
            ],
            "dependents": [],
            "stale_dependents": [],
            "values": [{"name": "Idle", "display_name": "Idle", "value": 0, "hidden": False}],
            "warnings": [],
        }

    def test_router_keeps_applied_saved_outcome_and_bounds_nested_referencers(self):
        payload = self._oversized_update("data.update_user_enum")
        router, _ = _router_with_mock("data", payload)

        text = router("update_user_enum", {"asset_path": "/Game/Data/UDE_Large"})
        result = json.loads(text)

        assert len(text) <= MAX_RESPONSE_CHARS
        assert result.get("_error") is None
        assert result["applied"] is True
        assert result["saved"] is True
        assert result["asset_path"] == "/Game/Data/UDE_Large"
        assert result["report_path"] == "Saved/CortexUserTypes/UDE_Large_abcd1234.json"
        assert result["reader_complete"] is False
        assert result.get("referencers_truncated") is True
        assert "_outcome_detail_omitted" in result
        if "operations" in result:
            assert len(result["operations"][0]["referencers"]) < 100

    def test_oversized_has_references_error_preserves_code_message_and_counts(self):
        payload = {
            "success": False,
            "_error": "HAS_REFERENCES",
            "_message": (
                "Cannot remove enum value(s) "
                + ("LongValue_" + ("V" * 600) + ", ") * 80
                + "Active: 100 reference(s) use values whose meaning changes; pass force=true to remove and remap"
            ),
            "asset_path": "/Game/Data/UDE_Large",
            "removed_values": ["Active"],
            "usage_count": 100,
            "renumbering": [
                {"name": f"V{i}", "old_value": i, "new_value": i - 1, "note": "N" * 500}
                for i in range(100)
            ],
            "referencers": [
                {"asset_path": "/Game/Temp/DT_LargeReport.DT_LargeReport", "row_name": f"Row_{i}_" + ("R" * 500)}
                for i in range(100)
            ],
        }
        router, _ = _router_with_mock("data", payload)

        text = router("update_user_enum", {"asset_path": "/Game/Data/UDE_Large", "remove": ["Active"]})
        result = json.loads(text)

        assert len(text) <= MAX_RESPONSE_CHARS
        assert result["success"] is False
        assert result["_error"] == "HAS_REFERENCES"
        assert "force=true" in result["_message"]
        assert result["asset_path"] == "/Game/Data/UDE_Large"
        assert result["usage_count"] == 100
        assert result["referencers_count"] == 100
        assert result["renumbering_count"] == 100
        assert result["reader_complete"] is False
        assert result.get("_outcome_detail_omitted")

    def test_dry_run_outcome_is_preserved(self):
        payload = self._oversized_update("data.update_user_enum")
        payload.update({"dry_run": True, "applied": False, "would_apply": True, "saved": False})
        payload.pop("report_path", None)
        router, _ = _router_with_mock("data", payload)

        text = router("update_user_enum", {"asset_path": "/Game/Data/UDE_Large", "dry_run": True})
        result = json.loads(text)

        assert len(text) <= MAX_RESPONSE_CHARS
        assert result.get("_error") is None
        assert result["dry_run"] is True
        assert result["would_apply"] is True
        assert result["applied"] is False
        assert result["reader_complete"] is False
        assert "out_path" in result["_suggestion"]
