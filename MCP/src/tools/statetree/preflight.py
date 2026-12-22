"""Planning and preflight for statetree_compose: every step is checked before anything is written."""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from typing import Any

# slot -> (owner kind, node base); only slots with the same base can exchange nodes.
_SLOTS = {
    "task": ("state", "task"),
    "single_task": ("state", "task"),
    "enter_condition": ("state", "condition"),
    "consideration": ("state", "consideration"),
    "transition_condition": ("transition", "condition"),
    "global_task": ("tree", "task"),
    "evaluator": ("tree", "evaluator"),
}
_DUMPED_SLOTS = {
    "task": "task",
    "singletask": "single_task",
    "entercondition": "enter_condition",
    "consideration": "consideration",
    "transitioncondition": "transition_condition",
    "globaltask": "global_task",
    "evaluator": "evaluator",
}
_STATE_TYPES = {"state", "group", "linked", "linkedasset", "subtree"}
_BINDING_KINDS = {"node", "state_parameter", "tree_parameter", "context"}
NODE_COMMANDS = {"add_node", "move_node", "remove_node", "set_node_properties", "add_binding", "remove_binding"}
SUPPORTED_COMMANDS = {
    "add_state",
    "remove_state",
    "rename_state",
    "move_state",
    "set_state_properties",
    "add_transition",
    "remove_transition",
    "set_transition_properties",
} | NODE_COMMANDS
# The commands whose created id an alias can name.
_ALIAS_KINDS = {"add_node": "node", "add_transition": "transition"}
_ALIAS_PATTERN = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_GUID_PATTERN = re.compile(r"[0-9a-f]{32}")
_NODE_KEYS = {
    "slot", "class", "alias", "name", "index", "properties",
    "owner_ref", "state_id", "state_path", "transition_id",
}
_BINDING_KEYS = {"to_ref", "to_path", "from_ref", "from_path", "kind", "completion", "to_struct_part", "from_struct_part"}


@dataclass
class Step:
    """One statetree command. Params may name aliases; they are replaced by the created ids at execution."""

    command: str
    params: dict[str, Any]
    # The name under which the id this step creates is referenced; generated names start with '#'.
    alias: str | None = None
    # A `bindings` shorthand, turned into params once its references can be told apart.
    binding: dict[str, Any] | None = None
    # Its properties["enabled"] is the stored value of the transition, known only once the tree is read.
    restore_enabled: bool = False


@dataclass(eq=False)
class _State:
    name: str
    parent: "_State | None" = None
    state_type: str = "state"
    state_id: str | None = None

    def path(self) -> str:
        return f"{self.parent.path()}/{self.name}" if self.parent else self.name

    def is_within(self, other: "_State") -> bool:
        node: _State | None = self
        while node is not None:
            if node is other:
                return True
            node = node.parent
        return False


@dataclass(eq=False)
class _Node:
    slot: str
    # _State, a transition key, or None for the tree.
    owner: Any
    # Set for a node this call creates.
    class_path: str | None = None


@dataclass
class ClassCheck:
    """What the editor has to confirm: the planned (slot, class) pairs and the property names used on them."""

    # A class of None asks only whether the schema has the slot (an existing node changes slot).
    types: list[tuple[str, str | None]] = field(default_factory=list)
    # (slot, class), where it was written, property path, struct part
    paths: list[tuple[tuple[str, str], str, str, str | None]] = field(default_factory=list)


def _guid(value: str) -> str | None:
    """A node GUID in any format the editor parses, normalised."""
    text = value.strip("{}()").replace("-", "").lower()
    return text if _GUID_PATTERN.fullmatch(text) else None


def _text(params: dict[str, Any], key: str) -> str | None:
    value = params.get(key)
    return value if isinstance(value, str) and value else None


def _items(value: Any, name: str) -> list[dict[str, Any]]:
    if value is None:
        return []
    if not isinstance(value, list) or not all(isinstance(item, dict) for item in value):
        raise ValueError(f"{name} must be a list of objects")
    return value


def _refuse_unknown_keys(item: dict[str, Any], allowed: set[str], name: str) -> None:
    unknown = sorted(set(item) - allowed)
    if not unknown:
        return
    hint = "; use the top-level dry_run argument" if "dry_run" in unknown else ""
    raise ValueError(f"Unknown key(s) in {name}: {', '.join(unknown)}{hint}")


def _user_alias(alias: Any) -> str | None:
    """A caller-chosen alias; names starting with '#' are generated here and never accepted from outside."""
    if alias is not None and (not isinstance(alias, str) or not _ALIAS_PATTERN.fullmatch(alias) or _guid(alias)):
        raise ValueError(f"Invalid alias {alias!r}: use an identifier that is not a GUID")
    return alias


def _normalize_operation(operation: dict[str, Any]) -> Step:
    """Normalize an explicit operation spec to a step."""
    command = operation.get("command") or operation.get("op")
    if not isinstance(command, str) or not command:
        raise ValueError("Operation missing 'command'")

    params = dict(operation.get("params") or {})
    if not params:
        params = {key: value for key, value in operation.items() if key not in {"command", "op", "params"}}

    if command.startswith("statetree."):
        command = command.split(".", 1)[1]
    if command not in SUPPORTED_COMMANDS:
        raise ValueError(f"Unsupported StateTree compose command: {command}")
    if command in NODE_COMMANDS and "dry_run" in params:
        raise ValueError(f"{command} takes no dry_run inside compose; use the top-level dry_run argument")

    alias = _user_alias(params.pop("alias", None)) if command in _ALIAS_KINDS else None
    return Step(command, params, alias)


def _removal_steps(removals: dict | list | None) -> list[Step]:
    steps: list[Step] = []
    if isinstance(removals, dict):
        steps += [Step("remove_state", dict(state)) for state in removals.get("states", [])]
        steps += [Step("remove_transition", dict(transition)) for transition in removals.get("transitions", [])]
    elif isinstance(removals, list):
        for removal in removals:
            if removal.get("command") or removal.get("op"):
                steps.append(_normalize_operation(removal))
                continue
            removal_type = removal.get("type")
            if removal_type not in ("state", "transition"):
                raise ValueError("Removal entries must specify type 'state' or 'transition'")
            steps.append(Step(f"remove_{removal_type}", {k: v for k, v in removal.items() if k != "type"}))
    return steps


def _node_steps(nodes: list[dict[str, Any]]) -> list[Step]:
    steps: list[Step] = []
    for index, node in enumerate(nodes):
        _refuse_unknown_keys(node, _NODE_KEYS, f"nodes[{index}]")
        params = {k: v for k, v in node.items() if k not in ("alias", "properties")}
        alias = _user_alias(node.get("alias"))
        properties = node.get("properties")
        if properties is None:
            steps.append(Step("add_node", params, alias))
            continue
        reference = alias or f"#node{index}"
        steps.append(Step("add_node", params, reference))
        steps.append(Step("set_node_properties", {"node_id": reference, "properties": properties}))
    return steps


def synthesize_steps(
    *,
    operations: list[dict] | None,
    node_removals: list[dict] | None,
    removals: dict | list | None,
    states: list[dict] | None,
    transitions: list[dict] | None,
    nodes: list[dict] | None,
    bindings: list[dict] | None,
) -> list[Step]:
    """Order explicit operations and shorthands so that every step follows what it refers to."""
    steps = [_normalize_operation(operation) for operation in operations or []]
    for index, removal in enumerate(_items(node_removals, "node_removals")):
        _refuse_unknown_keys(removal, {"node_id"}, f"node_removals[{index}]")
        steps.append(Step("remove_node", dict(removal)))
    steps += _removal_steps(removals)
    steps += [Step("add_state", dict(state)) for state in states or []]
    for transition in _items(transitions, "transitions"):
        params = dict(transition)
        alias = _user_alias(params.pop("alias", None))
        steps.append(Step("add_transition", params, alias))
    steps += _node_steps(_items(nodes, "nodes"))
    for index, binding in enumerate(_items(bindings, "bindings")):
        _refuse_unknown_keys(binding, _BINDING_KEYS, f"bindings[{index}]")
        steps.append(Step("add_binding", {}, binding=binding))
    _defer_listeners(steps)
    return steps


def _is_on_delegate(trigger: Any) -> bool:
    """A trigger value the editor parses as OnDelegate."""
    return str(trigger).rpartition("::")[2].replace(" ", "").lower() == "ondelegate"


def _transition_fields(step: Step) -> dict[str, Any] | None:
    """The transition params a step writes."""
    if step.command == "add_transition":
        return step.params
    if step.command == "set_transition_properties":
        properties = step.params.get("properties")
        return properties if isinstance(properties, dict) else None
    return None


def needs_nodes(step: Step) -> bool:
    """Whether preflight has to know the existing nodes to check this step."""
    return step.command in NODE_COMMANDS or "delegate" in (_transition_fields(step) or {})


def _binding_kind(value: Any) -> str:
    if not isinstance(value, str) or value.lower() not in _BINDING_KINDS:
        raise ValueError(f"Invalid binding kind '{value}': expected one of {', '.join(sorted(_BINDING_KINDS))}")
    return value.lower()


def _binding_source(spec: dict[str, Any]) -> dict[str, Any]:
    """The add_binding source of a `bindings` shorthand."""
    kind = _binding_kind(spec.get("kind") or "node")
    source: dict[str, Any] = {"kind": kind}
    from_ref = spec.get("from_ref")
    if from_ref is not None:
        if kind == "tree_parameter":
            raise ValueError("a tree_parameter source takes no from_ref")
        if kind == "state_parameter":
            source["state_id" if _guid(str(from_ref)) else "state_path"] = from_ref
        else:
            source["node_id" if kind == "node" else "context_name"] = from_ref
    for key, name in (("from_path", "property_path"), ("completion", "completion"), ("from_struct_part", "struct_part")):
        if spec.get(key):
            source[name] = spec[key]
    return source


def _listener_source(step: Step, transition: str) -> dict[str, Any] | None:
    """The source of a binding step that wires the listener of `transition`."""
    if step.command != "add_binding":
        return None
    if step.binding is not None:
        spec = step.binding
        wired = str(spec.get("to_ref", "")).lower() == transition.lower() and spec.get("to_path") == "DelegateListener"
        return _binding_source(spec) if wired and not spec.get("to_struct_part") else None
    target, source = step.params.get("target"), step.params.get("source")
    if not isinstance(target, dict) or not isinstance(source, dict):
        return None
    wired = (str(target.get("transition_id", "")).lower() == transition.lower()
             and target.get("property_path") == "DelegateListener")
    return source if wired else None


def _defer_listeners(steps: list[Step]) -> None:
    """Transitions are written before nodes exist: an OnDelegate step without `delegate` that a later binding wires runs
    as a disabled OnTick one (which accepts every other field, and stays inert if a later step fails), and the binding
    step becomes the switch to OnDelegate."""
    for index, step in enumerate(steps):
        fields = _transition_fields(step)
        if fields is None or "delegate" in fields or not _is_on_delegate(fields.get("trigger")):
            continue
        transition = step.alias if step.command == "add_transition" else _text(step.params, "transition_id")
        if transition is None:
            continue
        for later in range(index + 1, len(steps)):
            source = _listener_source(steps[later], transition)
            if source is None:
                continue
            placeholder = {**fields, "trigger": "OnTick", "enabled": False}
            if step.command == "add_transition":
                enabled = fields.get("enabled", True)
                step.params = placeholder
            else:
                enabled = _planned_enabled(steps[:index + 1], transition)
                step.params = {**step.params, "properties": placeholder}
            # The binding operation's own save / compile / expected_fingerprint stay with the step that replaces it.
            own = {key: value for key, value in steps[later].params.items() if key not in ("target", "source")}
            steps[later] = Step("set_transition_properties", {
                **own,
                "transition_id": transition,
                "properties": {"trigger": "OnDelegate", "delegate": source, "enabled": enabled},
            }, restore_enabled=enabled is None)
            break


def _planned_enabled(steps: list[Step], transition: str) -> Any:
    """The enabled value the steps write to an existing or aliased transition; None when they write none."""
    for step in reversed(steps):
        owner = step.alias if step.command == "add_transition" else step.params.get("transition_id")
        fields = _transition_fields(step)
        if fields is not None and owner == transition and "enabled" in fields:
            return fields["enabled"]
    return None


class PlannedTree:
    """The tree as it will be after each step, mirroring how the editor resolves selectors."""

    def __init__(self, steps: list[Step]):
        self.states: list[_State] = []
        self.transitions: dict[str, _State] = {}
        # Transitions that have a delegate listener at this point of the plan.
        self.listeners: set[str] = set()
        # Whether each transition read from the tree is enabled.
        self.enabled: dict[str, bool] = {}
        self.nodes: dict[str, _Node] = {}
        self.checks = ClassCheck()
        self.declared: dict[str, str] = {}
        self._steps = steps
        self._generated = 0
        for step in steps:
            if step.alias is None:
                continue
            alias = step.alias
            if alias in self.declared:
                raise ValueError(f"Alias '{alias}' is declared twice")
            self.declared[alias] = _ALIAS_KINDS[step.command]

    # --- seeding -----------------------------------------------------------------------------

    def seed_new_asset(self, root_name: str) -> None:
        self.states.append(_State(root_name or "Root"))

    def seed_from_dump(self, dump: dict[str, Any]) -> None:
        states = dump.get("states")
        if not isinstance(states, list):
            raise ValueError("StateTree preflight expected dump_tree to return states")

        entries = [entry for entry in states if isinstance(entry, dict)]
        by_id: dict[str, _State] = {}
        planned: list[_State] = []
        for entry in entries:
            path = str(entry.get("path") or "")
            state = _State(
                name=str(entry.get("name") or path.rsplit("/", 1)[-1]),
                state_type=str(entry.get("type") or "state").lower(),
                state_id=entry.get("id"),
            )
            planned.append(state)
            if state.state_id:
                by_id[state.state_id] = state

        for entry, state in zip(entries, planned):
            for child_id in entry.get("children") or []:
                if child_id in by_id:
                    by_id[child_id].parent = state
        for entry, state in zip(entries, planned):
            prefix = str(entry.get("path") or "").rpartition("/")[0]
            if state.parent is None and prefix:
                state.parent = next((s for s, e in zip(planned, entries) if e.get("path") == prefix), None)
        self.states = planned

        for entry, state in zip(entries, planned):
            for node in entry.get("nodes") or []:
                self._seed_node(node, state)
            for transition in entry.get("transitions") or []:
                key = str(transition.get("id", "")).lower()
                self.transitions[key] = state
                self.enabled[key] = transition.get("enabled", True)
                if transition.get("delegate"):
                    self.listeners.add(key)
                for node in transition.get("conditions") or []:
                    self._seed_node(node, key)
        for node in (dump.get("evaluators") or []) + (dump.get("global_tasks") or []):
            self._seed_node(node, None)

    def _seed_node(self, node: dict[str, Any], owner: Any) -> None:
        key = _guid(str(node.get("id", "")))
        slot = _DUMPED_SLOTS.get(str(node.get("kind", "")).lower())
        if key and slot:
            self.nodes[key] = _Node(slot, owner)

    # --- resolution --------------------------------------------------------------------------

    def _state(self, params: dict[str, Any], id_key: str, path_key: str, *, default_root: bool = False) -> _State | None:
        state_id = _text(params, id_key)
        state_path = _text(params, path_key)
        if state_id and state_path:
            raise ValueError(f"Specify exactly one of {id_key} or {path_key}")
        if state_id:
            for state in self.states:
                if state.state_id and state.state_id.lower() == state_id.lower():
                    return state
            raise ValueError(f"State not found: {state_id}")
        if state_path:
            matches = [s for s in self.states if s.path().lower() == state_path.lower()]
            if not matches:
                raise ValueError(f"State path not found: {state_path}")
            if len(matches) > 1:
                raise ValueError(f"State path is ambiguous: {state_path}")
            return matches[0]
        return self.states[0] if default_root and self.states else None

    def _alias_target(self, value: str, kind: str) -> bool:
        """Whether value is an alias; refuses one of the wrong kind or one used before its step."""
        if value not in self.declared:
            return False
        if self.declared[value] != kind:
            raise ValueError(f"Alias '{value}' names a {self.declared[value]}, not a {kind}")
        planned = self.nodes if kind == "node" else self.transitions
        if value not in planned:
            raise ValueError(f"Alias '{value}' is used before the step that creates it, or after it was removed")
        return True

    def _node(self, value: Any, field_name: str) -> str:
        if not isinstance(value, str) or not value:
            raise ValueError(f"{field_name} is required")
        if self._alias_target(value, "node"):
            return value
        key = _guid(value)
        if key is None:
            raise ValueError(f"Unknown alias or node id: {value}")
        if key not in self.nodes:
            raise ValueError(f"Node not found: {value}")
        return key

    def _transition(self, value: Any, field_name: str) -> str:
        if not isinstance(value, str) or not value:
            raise ValueError(f"{field_name} is required")
        if self._alias_target(value, "transition"):
            return value
        if value.lower() not in self.transitions:
            raise ValueError(f"Unknown alias or transition id: {value}")
        return value.lower()

    def _generate_key(self) -> str:
        self._generated += 1
        return f"#{self._generated}"

    # --- steps -------------------------------------------------------------------------------

    def apply(self, step: Step) -> None:
        """Check one step against the planned tree, then record its effect."""
        getattr(self, f"_{step.command}")(step)

    def _add_state(self, step: Step) -> None:
        params = step.params
        parent = self._state(params, "parent_state_id", "parent_state_path", default_root=True)
        name = self._name(params.get("name"))
        if name is None:
            raise ValueError("add_state needs a name")
        state = _State(name, parent)
        if "type" in params:
            state.state_type = self._state_type(params["type"])
        self.states.append(state)

    @staticmethod
    def _name(value: Any) -> str | None:
        """A state name as the editor reads it: any non-empty JSON scalar."""
        if isinstance(value, bool):
            return "true" if value else "false"
        if isinstance(value, float) and value.is_integer():
            return str(int(value))
        if isinstance(value, (int, float)):
            return str(value)
        return value if isinstance(value, str) and value else None

    @staticmethod
    def _state_type(value: Any) -> str:
        state_type = str(value).rpartition("::")[2].lower()
        if state_type not in _STATE_TYPES:
            raise ValueError(f"Invalid state type: {value}")
        return state_type

    def _remove_state(self, step: Step) -> None:
        removed = self._state(step.params, "state_id", "state_path", default_root=True)
        if removed is None:
            return
        if removed.parent is None:
            raise ValueError("remove_state cannot remove the root state")
        if not step.params.get("remove_children") and any(s.parent is removed for s in self.states):
            raise ValueError(f"State '{removed.path()}' has child states; use remove_children=true")
        gone = [s for s in self.states if s.is_within(removed)]
        self.states = [s for s in self.states if s not in gone]
        self._drop_transitions([key for key, owner in self.transitions.items() if owner in gone])
        self.nodes = {key: node for key, node in self.nodes.items() if node.owner not in gone}

    def _drop_transitions(self, keys: list[str]) -> None:
        for key in keys:
            del self.transitions[key]
        self.nodes = {key: node for key, node in self.nodes.items() if node.owner not in keys}

    def _rename_state(self, step: Step) -> None:
        state = self._state(step.params, "state_id", "state_path", default_root=True)
        name = self._name(step.params.get("name"))
        if state is not None and name is not None:
            state.name = name

    def _set_state_properties(self, step: Step) -> None:
        state = self._state(step.params, "state_id", "state_path", default_root=True)
        properties = step.params.get("properties")
        if state is None or not isinstance(properties, dict):
            return
        if "type" in properties:
            state.state_type = self._state_type(properties["type"])
        state.name = self._name(properties.get("name")) or state.name

    def _move_state(self, step: Step) -> None:
        state = self._state(step.params, "state_id", "state_path", default_root=True)
        parent = self._state(step.params, "new_parent_state_id", "new_parent_state_path")
        if state is not None and parent is not None:
            if parent.is_within(state):
                raise ValueError("move_state cannot move a state into itself or one of its descendants")
            state.parent = parent

    def _add_transition(self, step: Step) -> None:
        source = self._state(step.params, "source_state_id", "source_state_path", default_root=True)
        if not self._target(step.params):
            raise ValueError("add_transition needs a target state (target_state_id or target_state_path)")
        key = step.alias or self._generate_key()
        self._listener(step.params, key)
        self.transitions[key] = source

    def _target(self, params: dict[str, Any]) -> bool:
        """Check the target a step writes; False when it writes none, or a goto without a state."""
        target = params.get("target")
        if target is None:
            return self._state(params, "target_state_id", "target_state_path") is not None
        if not isinstance(target, dict):
            raise ValueError("target must be an object with a kind")
        if str(target.get("kind", "")).replace("_", "").lower() in ("goto", "gotostate"):
            return self._state(target, "state_id", "state_path") is not None
        if "state_id" in target or "state_path" in target:
            raise ValueError("Only a goto target takes a state")
        return True

    def _listener(self, fields: dict[str, Any], key: str) -> None:
        """An OnDelegate step needs a listener, given here or already planned."""
        if "delegate" not in fields:
            if _is_on_delegate(fields.get("trigger")) and key not in self.listeners:
                raise ValueError(
                    "An OnDelegate transition needs a listener: give delegate, or a bindings[] entry "
                    "targeting its DelegateListener")
            return
        source = fields["delegate"]
        if not isinstance(source, dict) or _binding_kind(source.get("kind")) != "node":
            raise ValueError("delegate takes a node source: {kind: 'node', node_id, property_path | completion}")
        node = self._node(source.get("node_id"), "delegate node_id")
        path = _text(source, "property_path")
        if (path is None) == (not source.get("completion")):
            raise ValueError("A node source needs exactly one of a property path (from_path) or a completion")
        self._check_path(node, "delegate", path, source.get("struct_part"))
        self.listeners.add(key)

    def _remove_transition(self, step: Step) -> None:
        self._state(step.params, "state_id", "state_path")
        self._drop_transitions([self._transition(step.params.get("transition_id"), "transition_id")])

    def _set_transition_properties(self, step: Step) -> None:
        self._state(step.params, "state_id", "state_path")
        key = self._transition(step.params.get("transition_id"), "transition_id")
        properties = step.params.get("properties")
        if isinstance(properties, dict):
            if step.restore_enabled:
                properties["enabled"] = self.enabled.get(key, True)
            if "target" in properties and not self._target(properties):
                raise ValueError("A goto target needs a state (state_id or state_path)")
            self._state(properties, "target_state_id", "target_state_path")
            self._listener(properties, key)

    # --- nodes -------------------------------------------------------------------------------

    @staticmethod
    def _slot(value: Any) -> str:
        slot = str(value or "").lower()
        if slot not in _SLOTS:
            raise ValueError(f"Invalid slot '{value}': expected one of {', '.join(_SLOTS)}")
        return slot

    def _resolve_owner_ref(self, slot: str, params: dict[str, Any]) -> None:
        """Turn the `owner_ref` shorthand into the selector add_node takes for this slot."""
        reference = params.pop("owner_ref", None)
        if reference is None:
            return
        if any(params.get(key) for key in ("state_id", "state_path", "transition_id")):
            raise ValueError("Give either owner_ref or an explicit owner selector")
        if not isinstance(reference, str) or not reference:
            raise ValueError("owner_ref must be a non-empty string")
        kind = _SLOTS[slot][0]
        if kind == "tree":
            raise ValueError(f"slot {slot} belongs to the tree and takes no owner")
        if kind == "transition":
            params["transition_id"] = reference
        else:
            params["state_id" if _guid(reference) else "state_path"] = reference

    def _owner(self, slot: str, params: dict[str, Any], id_key: str, path_key: str, transition_key: str) -> Any:
        kind = _SLOTS[slot][0]
        has_state = bool(_text(params, id_key) or _text(params, path_key))
        has_transition = bool(_text(params, transition_key))
        if kind == "tree":
            if has_state or has_transition:
                raise ValueError(f"slot {slot} belongs to the tree and takes no owner")
            return None
        if kind == "state":
            if has_transition or not has_state:
                raise ValueError(f"slot {slot} needs a state owner ({id_key} or {path_key})")
            return self._state(params, id_key, path_key)
        if not has_transition:
            raise ValueError(f"slot {slot} needs a transition owner ({transition_key})")
        self._state(params, id_key, path_key)
        return self._transition(params[transition_key], transition_key)

    def _check_placement(self, slot: str, owner: Any, moving: str | None = None) -> None:
        if slot in ("task", "single_task") and owner.state_type not in ("state", "subtree"):
            raise ValueError(f"Only State and Subtree states run tasks; '{owner.path()}' is a {owner.state_type} state")
        if slot == "single_task" and any(
            node.slot == "single_task" and node.owner is owner for key, node in self.nodes.items() if key != moving
        ):
            raise ValueError(f"State '{owner.path()}' already has a single task")

    def _check_index(self, params: dict[str, Any], slot: str, owner: Any, moving: str | None = None) -> None:
        if "index" not in params:
            return
        if slot == "single_task":
            raise ValueError("single_task takes no index")
        index = params["index"]
        if type(index) not in (int, float) or index < 0 or index % 1 != 0:
            raise ValueError("index must be a non-negative integer")
        count = sum(
            1 for key, node in self.nodes.items() if key != moving and node.slot == slot and node.owner == owner
        )
        if index > count:
            raise ValueError(f"index {int(index)} is out of range (0..{count})")

    def _add_node(self, step: Step) -> None:
        params = step.params
        slot = self._slot(params.get("slot"))
        class_path = _text(params, "class")
        if class_path is None:
            raise ValueError("add_node needs a class")
        self._resolve_owner_ref(slot, params)
        owner = self._owner(slot, params, "state_id", "state_path", "transition_id")
        self._check_placement(slot, owner)
        if slot == "single_task" and "name" in params:
            raise ValueError("single_task takes no name: the engine names it after its state")
        self._check_index(params, slot, owner)
        self.nodes[step.alias or self._generate_key()] = _Node(slot, owner, class_path)
        self._require(slot, class_path)

    def _require(self, slot: str, class_path: str | None) -> None:
        if (slot, class_path) not in self.checks.types:
            self.checks.types.append((slot, class_path))

    def _move_node(self, step: Step) -> None:
        params = step.params
        key = self._node(params.get("node_id"), "node_id")
        node = self.nodes[key]
        slot = self._slot(params["new_slot"]) if params.get("new_slot") else node.slot
        if _SLOTS[slot][1] != _SLOTS[node.slot][1]:
            raise ValueError(f"A {node.slot} node cannot move to slot {slot}")
        owner_keys = ("new_state_id", "new_state_path", "new_transition_id")
        if any(params.get(name) for name in owner_keys) or _SLOTS[slot][0] != _SLOTS[node.slot][0]:
            owner = self._owner(slot, params, *owner_keys)
        else:
            owner = node.owner
        if slot != node.slot or owner != node.owner:
            self._check_placement(slot, owner, moving=key)
        self._check_index(params, slot, owner, moving=key)
        if slot != node.slot:
            self._require(slot, node.class_path)
        node.slot, node.owner = slot, owner

    def _remove_node(self, step: Step) -> None:
        del self.nodes[self._node(step.params.get("node_id"), "node_id")]

    def _set_node_properties(self, step: Step) -> None:
        key = self._node(step.params.get("node_id"), "node_id")
        properties = step.params.get("properties")
        if not isinstance(properties, dict) or not properties:
            raise ValueError("properties must be a non-empty object")
        for path in properties:
            self._check_path(key, "properties", path, "instance")

    # --- bindings ----------------------------------------------------------------------------

    def _check_path(self, node_key: str, where: str, path: Any, struct_part: Any) -> None:
        """Queue the property names used on a node this call creates, whose class the editor has yet to report."""
        node = self.nodes[node_key]
        if node.class_path is not None and isinstance(path, str) and path:
            part = struct_part if struct_part in ("instance", "node_struct") else None
            self.checks.paths.append(((node.slot, node.class_path), where, path, part))

    def _binding_params(self, spec: dict[str, Any]) -> dict[str, Any]:
        """The add_binding params of a `bindings` shorthand."""
        to_ref = spec.get("to_ref")
        is_transition = isinstance(to_ref, str) and (
            self.declared[to_ref] == "transition" if to_ref in self.declared else to_ref.lower() in self.transitions
        )
        target = {"transition_id" if is_transition else "node_id": to_ref, "property_path": spec.get("to_path")}
        if spec.get("to_struct_part"):
            target["struct_part"] = spec["to_struct_part"]

        return {"target": target, "source": _binding_source(spec)}

    def _add_binding(self, step: Step) -> None:
        if step.binding is not None:
            step.params = self._binding_params(step.binding)
        target = step.params.get("target")
        source = step.params.get("source")
        if not isinstance(target, dict) or not isinstance(source, dict):
            raise ValueError("add_binding needs target and source objects")

        path = _text(target, "property_path")
        if path is None:
            raise ValueError("A binding target needs a property path (to_path)")
        if ("node_id" in target) == ("transition_id" in target):
            raise ValueError("A binding target needs exactly one of node_id or transition_id")
        if "node_id" in target:
            key = self._node(target["node_id"], "target node_id (to_ref)")
            self._check_path(key, "binding target", path, target.get("struct_part"))
        else:
            key = self._transition(target["transition_id"], "target transition_id (to_ref)")
            if path == "DelegateListener":
                self.listeners.add(key)

        kind = _binding_kind(source.get("kind"))
        source_path = _text(source, "property_path")
        if kind == "node":
            key = self._node(source.get("node_id"), "source node_id (from_ref)")
            if (source_path is None) == (not source.get("completion")):
                raise ValueError("A node source needs exactly one of a property path (from_path) or a completion")
            self._check_path(key, "binding source", source_path, source.get("struct_part"))
        elif kind == "state_parameter":
            if self._state(source, "state_id", "state_path") is None:
                raise ValueError("A state_parameter source needs a state (from_ref)")
        if kind in ("state_parameter", "tree_parameter") and source_path is None:
            raise ValueError(f"A {kind} source needs a property path (from_path)")

    def _remove_binding(self, step: Step) -> None:
        if _text(step.params, "binding_id") is None:
            raise ValueError("remove_binding needs a binding_id")


def check_property_names(checks: ClassCheck, described: dict[tuple[str, str], dict[str, Any]]) -> None:
    """Refuse a path that starts with a name the planned node's class does not have (names compare as FNames)."""
    for node_type, where, path, part in checks.paths:
        report = described[node_type]
        names: list[str] = []
        if part in (None, "instance"):
            names += report.get("instance_properties", [])
        if part in (None, "node_struct"):
            names += report.get("node_properties", [])
        first = path.split(".", 1)[0].split("[", 1)[0]
        if first.lower() not in {name.lower() for name in names}:
            raise ValueError(f"{where}: class '{node_type[1]}' has no property '{first}' (of path '{path}')")
