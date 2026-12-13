"""MVVM domain surface tests (no editor required)."""

from __future__ import annotations

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, build_router_docstrings, get_registered_domains


MVVM_COMMANDS = {
    "create_viewmodel",
    "add_property",
    "attach",
    "bind_property",
    "bind_event",
    "add_list_extension",
    "add_condition",
    "repair",
    "list_bindings",
}


def _params(name: str) -> dict[str, dict]:
    for command in FALLBACK_COMMANDS["mvvm"]:
        if command["name"] == name:
            return {param["name"]: param for param in command.get("params", [])}
    raise AssertionError(f"{name} is not in the generated fallback")


def test_mvvm_is_a_core_domain() -> None:
    assert "mvvm" in CORE_DOMAINS
    assert "mvvm" in get_registered_domains(None)


def test_mvvm_fallback_exposes_all_nine_commands() -> None:
    assert {command["name"] for command in FALLBACK_COMMANDS["mvvm"]} == MVVM_COMMANDS


def test_bind_property_requires_the_binding_pair_and_conversion_is_optional() -> None:
    params = _params("bind_property")
    for name in ("widget_blueprint", "widget", "widget_property", "viewmodel", "vm_property"):
        assert params[name]["required"] is True
    for name in ("conversion", "mode", "compile", "save"):
        assert params[name]["required"] is False


def test_mutators_compile_by_default_and_save_is_opt_in() -> None:
    for name in ("attach", "bind_property", "bind_event", "add_list_extension", "add_condition"):
        params = _params(name)
        assert params["compile"]["required"] is False
        assert params["save"]["required"] is False


def test_mvvm_router_docstring_lists_every_command() -> None:
    docstring = build_router_docstrings(None)["mvvm"]
    assert "mvvm_cmd" in docstring
    for command in MVVM_COMMANDS:
        assert command in docstring
    assert "CONVERSION_REQUIRED" in docstring
