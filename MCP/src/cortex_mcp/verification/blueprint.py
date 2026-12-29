"""Blueprint verification helpers."""

from __future__ import annotations

from collections import Counter

from . import CheckResult, VerificationResult, check_exists, check_gte

# Short class name -> full UE class name. blueprint_compose accepts these and verification reads them back.
BP_CLASS_MAP = {
    "Event": "UK2Node_Event",
    "CustomEvent": "UK2Node_CustomEvent",
    "CallFunction": "UK2Node_CallFunction",
    "IfThenElse": "UK2Node_IfThenElse",
    "Branch": "UK2Node_IfThenElse",
    "Sequence": "UK2Node_ExecutionSequence",
    "VariableGet": "UK2Node_VariableGet",
    "VariableSet": "UK2Node_VariableSet",
    "Self": "UK2Node_Self",
    "Knot": "UK2Node_Knot",
    "MakeArray": "UK2Node_MakeArray",
    "Timeline": "UK2Node_Timeline",
    "SpawnActor": "UK2Node_SpawnActorFromClass",
    "CastTo": "UK2Node_DynamicCast",
    "SwitchEnum": "UK2Node_SwitchEnum",
    "SwitchString": "UK2Node_SwitchString",
    "SwitchInteger": "UK2Node_SwitchInteger",
    "AddDelegate": "UK2Node_AddDelegate",
    "BindEvent": "UK2Node_AddDelegate",
    "RemoveDelegate": "UK2Node_RemoveDelegate",
    "UnbindEvent": "UK2Node_RemoveDelegate",
    "ClearDelegate": "UK2Node_ClearDelegate",
    "UnbindAllEvents": "UK2Node_ClearDelegate",
    "CreateDelegate": "UK2Node_CreateDelegate",
    "CreateEvent": "UK2Node_CreateDelegate",  # Create Delegate object, NOT CustomEvent
    "Composite": "UK2Node_Composite",
    "MacroInstance": "UK2Node_MacroInstance",
}


def _normalize_node_class(class_name: str, params: dict | None = None) -> str:
    """Return the class name readback reports for a spec or readback node class."""
    full_name = BP_CLASS_MAP.get(class_name, class_name)
    if full_name.startswith("UK2Node_"):
        full_name = full_name[1:]
    # graph.add_node builds a Message node for an interface-message function call.
    call_kind = str((params or {}).get("call_kind", "")).lower()
    if full_name == "K2Node_CallFunction" and call_kind == "interface_message":
        return "K2Node_Message"
    return full_name


def verify_blueprint(spec: dict, readback: dict) -> VerificationResult:
    checks: dict[str, CheckResult] = {}
    info = readback.get("info", {})
    spec_variables = spec.get("variables", [])
    spec_functions = spec.get("functions", [])
    spec_nodes = spec.get("nodes", [])
    graph_name = spec.get("graph_name", "EventGraph")

    is_compiled = bool(info.get("is_compiled", False))
    if not is_compiled:
        return VerificationResult(
            verified=False,
            error_code="COMPILE_FAILED",
            skipped=["graph_exists", "graph_node_count", "node_count"],
            message="Structural verification skipped — Blueprint did not compile.",
            checks=checks,
        )

    name, check = check_gte("variables_count", len(spec_variables), len(info.get("variables", [])))
    checks[name] = check

    name, check = check_gte("functions_count", len(spec_functions), len(info.get("functions", [])))
    checks[name] = check

    graph_info = None
    for graph in info.get("graphs", []):
        if graph.get("name") == graph_name:
            graph_info = graph
            break

    name, check = check_exists("graph_exists", graph_info is not None)
    checks[name] = check

    if graph_info is not None:
        name, check = check_gte("graph_node_count", len(spec_nodes), graph_info.get("node_count", 0))
        checks[name] = check

    spec_classes = [
        (node["class"], _normalize_node_class(node["class"], node.get("params")))
        for node in spec_nodes
        if node.get("class")
    ]
    expected_class_counts = Counter(normalized for _, normalized in spec_classes)
    actual_class_counts = Counter(
        _normalize_node_class(node["class"]) for node in readback.get("nodes", []) if node.get("class")
    )
    for short_name, normalized in spec_classes:
        check_name = f"node_count:{short_name}"
        # One short name can build two classes (an ordinary and an interface-message CallFunction).
        if normalized == "K2Node_Message" and _normalize_node_class(short_name) != normalized:
            check_name = f"{check_name}(interface_message)"
        if check_name in checks:
            continue
        name, check = check_gte(
            check_name,
            expected_class_counts[normalized],
            actual_class_counts[normalized],
        )
        checks[name] = check

    verified = all(check.passed for check in checks.values())
    result = VerificationResult(verified=verified, checks=checks)
    if not verified:
        result.error_code = "VERIFICATION_FAILED"
    return result
