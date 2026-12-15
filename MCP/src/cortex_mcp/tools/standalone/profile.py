"""Explicit registration for the profile-aware operation schema tool."""

from __future__ import annotations

from cortex_mcp.operation_schema import build_profile_operation_schema


def register_profile_standalone_tools(mcp, connection) -> None:
    @mcp.tool(
        name="profile_operation_schema",
        description=(
            "Return the operation contract for one profile/domain/command: live-schema availability, "
            "profile policy, canonical execution shape and remaining correction budget. A failed "
            "live lookup keeps the full Unreal error triplet under `unreal_error`; live schemas "
            "require a running editor. The only profile is `UMGAuthoring`."
        ),
    )
    def profile_operation_schema(profile: str, domain: str, command: str) -> str:
        return build_profile_operation_schema(connection, profile, domain, command)
