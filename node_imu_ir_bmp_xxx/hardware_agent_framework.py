from __future__ import annotations

import json
import time
from collections import defaultdict, deque
from dataclasses import dataclass, field
from enum import Enum
from typing import Any, Deque, Mapping, Optional, Protocol


class LifecycleStage(str, Enum):
    PLANNED = "planned"
    DISPATCHED = "dispatched"
    ACKNOWLEDGED = "acknowledged"
    COMPLETED = "completed"
    TIMED_OUT = "timed_out"
    FAILED = "failed"


class RiskLevel(str, Enum):
    LOW = "low"
    MEDIUM = "medium"
    HIGH = "high"


class CommandPublisher(Protocol):
    def publish_command(
        self,
        subject: str,
        payload: str,
        qos: int = 0,
        retain: bool = False,
        timeout: float = 5.0,
    ) -> str:
        ...


@dataclass(frozen=True)
class ActionParameterSpec:
    name: str
    type_name: str
    description: str
    required: bool = True
    choices: Optional[tuple[Any, ...]] = None
    minimum: Optional[float] = None
    maximum: Optional[float] = None

    def validate(self, value: Any) -> list[str]:
        errors: list[str] = []

        if self.type_name == "string":
            if not isinstance(value, str):
                errors.append(f"parameter '{self.name}' must be a string")
                return errors
        elif self.type_name == "integer":
            if isinstance(value, bool) or not isinstance(value, int):
                errors.append(f"parameter '{self.name}' must be an integer")
                return errors
        elif self.type_name == "number":
            if isinstance(value, bool) or not isinstance(value, (int, float)):
                errors.append(f"parameter '{self.name}' must be a number")
                return errors
        elif self.type_name == "boolean":
            if not isinstance(value, bool):
                errors.append(f"parameter '{self.name}' must be a boolean")
                return errors

        if self.choices is not None and value not in self.choices:
            errors.append(
                f"parameter '{self.name}' must be one of: {', '.join(str(choice) for choice in self.choices)}"
            )

        if isinstance(value, (int, float)) and not isinstance(value, bool):
            if self.minimum is not None and value < self.minimum:
                errors.append(f"parameter '{self.name}' must be >= {self.minimum}")
            if self.maximum is not None and value > self.maximum:
                errors.append(f"parameter '{self.name}' must be <= {self.maximum}")

        return errors

    def to_tool_schema(self) -> dict[str, Any]:
        schema: dict[str, Any] = {
            "type": self.type_name,
            "description": self.description,
        }
        if self.choices is not None:
            schema["enum"] = list(self.choices)
        if self.minimum is not None:
            schema["minimum"] = self.minimum
        if self.maximum is not None:
            schema["maximum"] = self.maximum
        return schema


@dataclass(frozen=True)
class ActionSpec:
    capability_id: str
    action_name: str
    subject: str
    description: str
    parameters: tuple[ActionParameterSpec, ...] = ()
    response_message_type: str = "command_result"
    default_timeout_s: float = 5.0
    risk_level: RiskLevel = RiskLevel.LOW
    requires_confirmation: bool = False
    supports_batch: bool = False
    requires_online: bool = True

    def get_parameter(self, name: str) -> Optional[ActionParameterSpec]:
        for parameter in self.parameters:
            if parameter.name == name:
                return parameter
        return None


@dataclass(frozen=True)
class CapabilityCard:
    capability_id: str
    node_types: tuple[str, ...]
    description: str
    telemetry_fields: tuple[str, ...] = ()
    actions: tuple[ActionSpec, ...] = ()
    read_only: bool = False
    dynamic: bool = False

    def get_action(self, action_name: str) -> Optional[ActionSpec]:
        for action in self.actions:
            if action.action_name == action_name:
                return action
        return None


@dataclass
class NodeState:
    online: Optional[bool] = None
    last_status_envelope: Optional[dict[str, Any]] = None
    last_sensor_envelope: Optional[dict[str, Any]] = None
    last_response_envelope: Optional[dict[str, Any]] = None


@dataclass
class ActionExecution:
    execution_id: str
    node_id: str
    capability_id: str
    action_name: str
    subject: str
    parameters: dict[str, Any]
    timeout_s: float
    risk_level: RiskLevel
    lifecycle: LifecycleStage = LifecycleStage.PLANNED
    created_at: float = field(default_factory=time.time)
    updated_at: float = field(default_factory=time.time)
    response_envelope: Optional[dict[str, Any]] = None
    error: Optional[str] = None

    def transition(
        self,
        lifecycle: LifecycleStage,
        *,
        response_envelope: Optional[dict[str, Any]] = None,
        error: Optional[str] = None,
    ) -> None:
        self.lifecycle = lifecycle
        self.updated_at = time.time()
        if response_envelope is not None:
            self.response_envelope = response_envelope
        if error is not None:
            self.error = error

    def is_terminal(self) -> bool:
        return self.lifecycle in {
            LifecycleStage.COMPLETED,
            LifecycleStage.TIMED_OUT,
            LifecycleStage.FAILED,
        }

    def to_dict(self) -> dict[str, Any]:
        return {
            "execution_id": self.execution_id,
            "node_id": self.node_id,
            "capability_id": self.capability_id,
            "action_name": self.action_name,
            "subject": self.subject,
            "parameters": dict(self.parameters),
            "timeout_s": self.timeout_s,
            "risk_level": self.risk_level.value,
            "lifecycle": self.lifecycle.value,
            "response_envelope": self.response_envelope,
            "error": self.error,
            "created_at": self.created_at,
            "updated_at": self.updated_at,
        }


@dataclass
class NodeRecord:
    node_id: str
    node_type: Optional[str] = None
    profile_name: Optional[str] = None
    last_seen_ms: Optional[int] = None
    state: NodeState = field(default_factory=NodeState)
    aliases: set[str] = field(default_factory=set)
    groups: set[str] = field(default_factory=set)
    tags: set[str] = field(default_factory=set)
    capability_ids: set[str] = field(default_factory=set)
    recent_responses: Deque[dict[str, Any]] = field(default_factory=lambda: deque(maxlen=10))
    recent_actions: Deque[str] = field(default_factory=lambda: deque(maxlen=10))

    def to_summary(self) -> dict[str, Any]:
        return {
            "node_id": self.node_id,
            "node_type": self.node_type,
            "profile_name": self.profile_name,
            "online": self.state.online,
            "last_seen_ms": self.last_seen_ms,
            "aliases": sorted(self.aliases),
            "groups": sorted(self.groups),
            "tags": sorted(self.tags),
            "capabilities": sorted(self.capability_ids),
        }


@dataclass(frozen=True)
class ActionGuardResult:
    allowed: bool
    errors: tuple[str, ...] = ()
    warnings: tuple[str, ...] = ()


REQUEST_INFO_ACTION = ActionSpec(
    capability_id="device_info",
    action_name="request_info",
    subject="info",
    description="Request the node's latest online/status snapshot.",
    parameters=(),
    default_timeout_s=5.0,
)

SET_LED_STATE_ACTION = ActionSpec(
    capability_id="led_control",
    action_name="set_led_state",
    subject="led",
    description="Set the node LED state.",
    parameters=(
        ActionParameterSpec(
            name="state",
            type_name="string",
            description="Target LED state.",
            choices=("on", "off", "toggle"),
        ),
    ),
    default_timeout_s=5.0,
)

SET_WS2812_EFFECT_ACTION = ActionSpec(
    capability_id="ws2812_control",
    action_name="set_ws2812_effect",
    subject="ws2812",
    description="Set a WS2812 ring effect and optional animation parameters.",
    parameters=(
        ActionParameterSpec(
            name="effect",
            type_name="string",
            description="Built-in WS2812 effect name.",
            choices=("off", "rainbow", "particles", "siri", "boot", "wifi_connecting", "mqtt_online", "status"),
        ),
        ActionParameterSpec(
            name="speed_ms",
            type_name="integer",
            description="Optional frame interval in milliseconds.",
            required=False,
            minimum=1,
            maximum=10000,
        ),
        ActionParameterSpec(
            name="brightness",
            type_name="integer",
            description="Optional brightness override.",
            required=False,
            minimum=0,
            maximum=255,
        ),
        ActionParameterSpec(
            name="hue",
            type_name="integer",
            description="Optional primary hue value.",
            required=False,
            minimum=0,
            maximum=360,
        ),
    ),
    default_timeout_s=8.0,
    risk_level=RiskLevel.MEDIUM,
    supports_batch=True,
)

CAPABILITY_REGISTRY: dict[str, CapabilityCard] = {
    "device_info": CapabilityCard(
        capability_id="device_info",
        node_types=("led", "pir", "env", "imu"),
        description="Common device info and state reporting capability.",
        telemetry_fields=("node_type", "fw_version", "net", "uptime_s", "resources"),
        actions=(REQUEST_INFO_ACTION,),
        read_only=False,
    ),
    "led_control": CapabilityCard(
        capability_id="led_control",
        node_types=("led",),
        description="Discrete LED control capability.",
        telemetry_fields=("led",),
        actions=(SET_LED_STATE_ACTION,),
        read_only=False,
    ),
    "ws2812_control": CapabilityCard(
        capability_id="ws2812_control",
        node_types=("led", "pir", "env", "imu"),
        description="Shared WS2812 ring control capability for nodes with the ring enabled.",
        telemetry_fields=("ws2812",),
        actions=(SET_WS2812_EFFECT_ACTION,),
        read_only=False,
        dynamic=True,
    ),
    "pir_motion": CapabilityCard(
        capability_id="pir_motion",
        node_types=("pir",),
        description="Read-only PIR motion sensing capability.",
        telemetry_fields=("motion", "gpio", "raw_level"),
        actions=(),
        read_only=True,
    ),
    "environment_sensing": CapabilityCard(
        capability_id="environment_sensing",
        node_types=("env",),
        description="Read-only AHT20 environment sensing capability.",
        telemetry_fields=("temperature_c", "humidity_percent"),
        actions=(),
        read_only=True,
    ),
    "imu_sensing": CapabilityCard(
        capability_id="imu_sensing",
        node_types=("imu",),
        description="Read-only MPU6050 sensing capability.",
        telemetry_fields=("accel", "gyro", "temperature_c", "roll_deg", "pitch_deg"),
        actions=(),
        read_only=True,
    ),
}

NODE_TYPE_CAPABILITIES: dict[str, tuple[str, ...]] = {
    "led": ("device_info", "led_control"),
    "pir": ("device_info", "pir_motion"),
    "env": ("device_info", "environment_sensing"),
    "imu": ("device_info", "imu_sensing"),
}

PROFILE_BY_NODE_TYPE: dict[str, str] = {
    "led": "sensor_led",
    "pir": "sensor_pir",
    "env": "sensor_env_aht20",
    "imu": "sensor_imu_mpu6050",
}

DEFAULT_HARDWARE_PROMPT_RULES: tuple[str, ...] = (
    "Never construct raw MQTT topics in the agent prompt path; always use semantic tools.",
    "Never guess unknown nodes; resolve them from registry, aliases, groups, or recent context.",
    "Check node status and capabilities before sending control actions.",
    "If a node is offline or lacks a capability, report that explicitly instead of attempting control.",
    "Treat missing command responses as pending or timed out; never assume success without evidence.",
    "Require explicit confirmation before any high-risk or batch action.",
)


class HardwareContextMemory:
    def __init__(self, max_recent_nodes: int = 20) -> None:
        self._recent_nodes: Deque[str] = deque(maxlen=max_recent_nodes)
        self._last_action_by_node: dict[str, str] = {}

    def remember_node(self, node_id: str) -> None:
        normalized = node_id.strip()
        if not normalized:
            return
        try:
            self._recent_nodes.remove(normalized)
        except ValueError:
            pass
        self._recent_nodes.appendleft(normalized)

    def remember_action(self, node_id: str, action_name: str) -> None:
        self._last_action_by_node[node_id] = action_name
        self.remember_node(node_id)

    def resolve_recent_reference(self, identifier: str) -> Optional[str]:
        normalized = identifier.strip().lower()
        if normalized in {"last", "recent", "last_node", "刚才那个", "最近那个"} and self._recent_nodes:
            return self._recent_nodes[0]
        return None

    def snapshot(self) -> dict[str, Any]:
        return {
            "recent_nodes": list(self._recent_nodes),
            "last_action_by_node": dict(self._last_action_by_node),
        }


class HardwareSystemModel:
    def __init__(self) -> None:
        self.nodes: dict[str, NodeRecord] = {}
        self.executions: dict[str, ActionExecution] = {}
        self._pending_by_node_subject: dict[tuple[str, str], Deque[str]] = defaultdict(deque)
        self._execution_counter = 0
        self.memory = HardwareContextMemory()

    @staticmethod
    def _normalize_identifier(identifier: str) -> str:
        return identifier.strip().lower()

    @staticmethod
    def _infer_node_type(node_id: str, payload: Optional[Mapping[str, Any]]) -> Optional[str]:
        if payload is not None:
            payload_type = payload.get("node_type")
            if isinstance(payload_type, str) and payload_type:
                return payload_type
        prefix, separator, _ = node_id.partition("_")
        if separator:
            return prefix
        return None

    @staticmethod
    def _parse_topic(topic: str) -> tuple[Optional[str], Optional[str], Optional[str], Optional[str]]:
        parts = [part for part in topic.split("/") if part]
        if len(parts) < 4:
            return None, None, None, None
        return parts[0], parts[1], parts[2], parts[3]

    @staticmethod
    def _parse_payload_text(payload_text: str) -> Any:
        try:
            return json.loads(payload_text)
        except json.JSONDecodeError:
            return payload_text

    def ensure_node(self, node_id: str, node_type: Optional[str] = None) -> NodeRecord:
        if node_id not in self.nodes:
            self.nodes[node_id] = NodeRecord(node_id=node_id)
        node = self.nodes[node_id]
        if node_type is not None and not node.node_type:
            node.node_type = node_type
            node.profile_name = PROFILE_BY_NODE_TYPE.get(node_type)
        self._refresh_capabilities(node)
        return node

    def register_node(
        self,
        node_id: str,
        *,
        node_type: Optional[str] = None,
        aliases: Optional[list[str]] = None,
        groups: Optional[list[str]] = None,
        tags: Optional[list[str]] = None,
    ) -> NodeRecord:
        node = self.ensure_node(node_id, node_type=node_type)
        for alias in aliases or []:
            if alias.strip():
                node.aliases.add(alias.strip())
        for group in groups or []:
            if group.strip():
                node.groups.add(group.strip())
        for tag in tags or []:
            if tag.strip():
                node.tags.add(tag.strip())
        self.memory.remember_node(node.node_id)
        return node

    def resolve_node(self, identifier: str) -> Optional[NodeRecord]:
        normalized = self._normalize_identifier(identifier)
        if not normalized:
            return None

        recent_match = self.memory.resolve_recent_reference(identifier)
        if recent_match is not None:
            return self.nodes.get(recent_match)

        if identifier in self.nodes:
            return self.nodes[identifier]

        for node in self.nodes.values():
            if self._normalize_identifier(node.node_id) == normalized:
                return node
            if any(self._normalize_identifier(alias) == normalized for alias in node.aliases):
                return node
        return None

    def _refresh_capabilities(self, node: NodeRecord) -> None:
        resolved_capabilities = set(node.capability_ids)
        if node.node_type is not None:
            resolved_capabilities.update(NODE_TYPE_CAPABILITIES.get(node.node_type, ()))

        status_payload = self.get_status_payload(node.node_id)
        ws2812_state = status_payload.get("ws2812") if isinstance(status_payload, dict) else None
        if isinstance(ws2812_state, dict) and ws2812_state.get("enabled") is True:
            resolved_capabilities.add("ws2812_control")

        node.capability_ids = resolved_capabilities
        if node.node_type is not None:
            node.profile_name = PROFILE_BY_NODE_TYPE.get(node.node_type)

    def ingest_message(self, topic: str, payload_text: str) -> Optional[NodeRecord]:
        _, scope, node_id, subject = self._parse_topic(topic)
        if scope is None or node_id is None or subject is None:
            return None

        envelope = self._parse_payload_text(payload_text)
        if not isinstance(envelope, dict):
            envelope = {
                "v": 1,
                "ts": int(time.time() * 1000),
                "node_id": node_id,
                "type": subject,
                "payload": {"raw": envelope},
            }

        payload = envelope.get("payload")
        if not isinstance(payload, dict):
            payload = {"value": payload}
            envelope["payload"] = payload

        inferred_type = self._infer_node_type(node_id, payload)
        node = self.ensure_node(node_id, node_type=inferred_type)
        node.last_seen_ms = int(envelope.get("ts", int(time.time() * 1000)))
        self.memory.remember_node(node.node_id)

        if scope == "status":
            node.state.last_status_envelope = envelope
            node.state.online = False if subject == "offline" else True
        elif scope == "sensor":
            node.state.last_sensor_envelope = envelope
        elif scope == "resp":
            node.state.last_response_envelope = envelope
            node.recent_responses.appendleft({"topic": topic, "envelope": envelope})
            self._link_response_to_execution(node_id, subject, envelope)

        self._refresh_capabilities(node)
        return node

    def _link_response_to_execution(self, node_id: str, subject: str, envelope: Mapping[str, Any]) -> None:
        pending_ids = self._pending_by_node_subject.get((node_id, subject))
        if not pending_ids:
            return

        execution_id = pending_ids.pop()
        execution = self.executions.get(execution_id)
        if execution is None:
            return

        payload = envelope.get("payload")
        result_value = payload.get("result") if isinstance(payload, dict) else None
        lifecycle = LifecycleStage.COMPLETED if result_value in {None, "ok"} else LifecycleStage.FAILED
        error = None if lifecycle == LifecycleStage.COMPLETED else str(result_value or "command_failed")
        execution.transition(lifecycle, response_envelope=dict(envelope), error=error)

    def get_status_payload(self, node_id: str) -> dict[str, Any]:
        node = self.nodes[node_id]
        envelope = node.state.last_status_envelope
        payload = envelope.get("payload") if isinstance(envelope, dict) else None
        return payload if isinstance(payload, dict) else {}

    def get_sensor_payload(self, node_id: str) -> dict[str, Any]:
        node = self.nodes[node_id]
        envelope = node.state.last_sensor_envelope
        payload = envelope.get("payload") if isinstance(envelope, dict) else None
        return payload if isinstance(payload, dict) else {}

    def get_capability_cards(self, node_id: str) -> list[CapabilityCard]:
        node = self.nodes[node_id]
        self._refresh_capabilities(node)
        cards: list[CapabilityCard] = []
        for capability_id in sorted(node.capability_ids):
            capability = CAPABILITY_REGISTRY.get(capability_id)
            if capability is not None:
                cards.append(capability)
        return cards

    def list_available_actions(self, node_id: str) -> list[ActionSpec]:
        actions: list[ActionSpec] = []
        for capability in self.get_capability_cards(node_id):
            actions.extend(capability.actions)
        return actions

    def create_execution(self, node_id: str, action_spec: ActionSpec, parameters: Mapping[str, Any]) -> ActionExecution:
        self._execution_counter += 1
        execution_id = f"exec-{self._execution_counter:05d}"
        execution = ActionExecution(
            execution_id=execution_id,
            node_id=node_id,
            capability_id=action_spec.capability_id,
            action_name=action_spec.action_name,
            subject=action_spec.subject,
            parameters=dict(parameters),
            timeout_s=action_spec.default_timeout_s,
            risk_level=action_spec.risk_level,
        )
        self.executions[execution_id] = execution
        self._pending_by_node_subject[(node_id, action_spec.subject)].append(execution_id)
        node = self.nodes[node_id]
        node.recent_actions.appendleft(execution_id)
        self.memory.remember_action(node_id, action_spec.action_name)
        return execution

    def mark_timeouts(self, now: Optional[float] = None) -> list[ActionExecution]:
        current_time = time.time() if now is None else now
        timed_out: list[ActionExecution] = []
        for execution in self.executions.values():
            if execution.is_terminal():
                continue
            if current_time - execution.created_at >= execution.timeout_s:
                execution.transition(LifecycleStage.TIMED_OUT, error="response_timeout")
                timed_out.append(execution)
        return timed_out


class ActionGuard:
    def __init__(self, system_model: HardwareSystemModel) -> None:
        self.system_model = system_model

    def validate(
        self,
        node: NodeRecord,
        action_spec: ActionSpec,
        parameters: Mapping[str, Any],
        *,
        confirmed: bool = False,
        batch_size: int = 1,
    ) -> ActionGuardResult:
        errors: list[str] = []
        warnings: list[str] = []

        if action_spec.capability_id not in node.capability_ids:
            errors.append(
                f"node '{node.node_id}' does not expose capability '{action_spec.capability_id}'"
            )

        if action_spec.requires_online and node.state.online is not True:
            errors.append(f"node '{node.node_id}' is not online")

        known_parameter_names = {parameter.name for parameter in action_spec.parameters}
        for parameter in action_spec.parameters:
            if parameter.required and parameter.name not in parameters:
                errors.append(f"missing required parameter '{parameter.name}'")
            if parameter.name in parameters:
                errors.extend(parameter.validate(parameters[parameter.name]))

        unexpected = sorted(name for name in parameters if name not in known_parameter_names)
        if unexpected:
            warnings.append(f"unexpected parameters ignored: {', '.join(unexpected)}")

        if batch_size > 1 and not action_spec.supports_batch:
            errors.append(f"action '{action_spec.action_name}' does not support batch execution")

        if (action_spec.requires_confirmation or action_spec.risk_level == RiskLevel.HIGH) and not confirmed:
            errors.append(f"action '{action_spec.action_name}' requires explicit confirmation")

        return ActionGuardResult(
            allowed=not errors,
            errors=tuple(errors),
            warnings=tuple(warnings),
        )


class HardwareAgentTools:
    def __init__(
        self,
        system_model: Optional[HardwareSystemModel] = None,
        publisher: Optional[CommandPublisher] = None,
    ) -> None:
        self.system_model = system_model or HardwareSystemModel()
        self.publisher = publisher
        self.guard = ActionGuard(self.system_model)

    def tool_schemas(self) -> list[dict[str, Any]]:
        return [
            {
                "name": "list_nodes",
                "description": "List known hardware nodes and their online state.",
                "input_schema": {
                    "type": "object",
                    "properties": {
                        "online_only": {"type": "boolean"},
                        "group": {"type": "string"},
                        "capability_id": {"type": "string"},
                    },
                },
            },
            {
                "name": "get_node_status",
                "description": "Get the latest status envelope for a node.",
                "input_schema": {
                    "type": "object",
                    "properties": {"node": {"type": "string"}},
                    "required": ["node"],
                },
            },
            {
                "name": "get_node_capabilities",
                "description": "Get capability cards for a node.",
                "input_schema": {
                    "type": "object",
                    "properties": {"node": {"type": "string"}},
                    "required": ["node"],
                },
            },
            {
                "name": "get_latest_sensor_data",
                "description": "Get the latest sensor envelope for a node.",
                "input_schema": {
                    "type": "object",
                    "properties": {"node": {"type": "string"}},
                    "required": ["node"],
                },
            },
            {
                "name": "get_recent_responses",
                "description": "Get recent response envelopes for a node.",
                "input_schema": {
                    "type": "object",
                    "properties": {
                        "node": {"type": "string"},
                        "limit": {"type": "integer", "minimum": 1, "maximum": 10},
                    },
                    "required": ["node"],
                },
            },
            {
                "name": "execute_node_action",
                "description": "Execute a semantic hardware action after capability and safety validation.",
                "input_schema": {
                    "type": "object",
                    "properties": {
                        "node": {"type": "string"},
                        "capability_id": {"type": "string"},
                        "action_name": {"type": "string"},
                        "parameters": {"type": "object"},
                        "confirmed": {"type": "boolean"},
                    },
                    "required": ["node", "capability_id", "action_name"],
                },
            },
        ]

    def bind_alias(self, node: str, alias: str) -> dict[str, Any]:
        resolved = self._require_node(node)
        resolved.aliases.add(alias.strip())
        return resolved.to_summary()

    def assign_group(self, node: str, group: str) -> dict[str, Any]:
        resolved = self._require_node(node)
        resolved.groups.add(group.strip())
        return resolved.to_summary()

    def list_nodes(
        self,
        *,
        online_only: bool = False,
        group: Optional[str] = None,
        capability_id: Optional[str] = None,
    ) -> list[dict[str, Any]]:
        nodes = sorted(self.system_model.nodes.values(), key=lambda item: item.node_id)
        results: list[dict[str, Any]] = []
        for node in nodes:
            if online_only and node.state.online is not True:
                continue
            if group is not None and group not in node.groups:
                continue
            if capability_id is not None and capability_id not in node.capability_ids:
                continue
            results.append(node.to_summary())
        return results

    def get_node_status(self, node: str) -> dict[str, Any]:
        resolved = self._require_node(node)
        return {
            "node": resolved.to_summary(),
            "status_envelope": resolved.state.last_status_envelope,
            "memory": self.system_model.memory.snapshot(),
        }

    def get_node_capabilities(self, node: str) -> list[dict[str, Any]]:
        resolved = self._require_node(node)
        capabilities = self.system_model.get_capability_cards(resolved.node_id)
        return [
            {
                "capability_id": capability.capability_id,
                "description": capability.description,
                "telemetry_fields": list(capability.telemetry_fields),
                "read_only": capability.read_only,
                "actions": [
                    {
                        "action_name": action.action_name,
                        "subject": action.subject,
                        "risk_level": action.risk_level.value,
                        "default_timeout_s": action.default_timeout_s,
                        "requires_confirmation": action.requires_confirmation,
                        "supports_batch": action.supports_batch,
                        "parameters": {
                            parameter.name: parameter.to_tool_schema() for parameter in action.parameters
                        },
                    }
                    for action in capability.actions
                ],
            }
            for capability in capabilities
        ]

    def get_latest_sensor_data(self, node: str) -> dict[str, Any]:
        resolved = self._require_node(node)
        return {
            "node": resolved.to_summary(),
            "sensor_envelope": resolved.state.last_sensor_envelope,
        }

    def get_recent_responses(self, node: str, limit: int = 5) -> list[dict[str, Any]]:
        resolved = self._require_node(node)
        return list(list(resolved.recent_responses)[: max(limit, 1)])

    def request_node_info(self, node: str) -> dict[str, Any]:
        return self.execute_node_action(node, "device_info", "request_info", {})

    def set_led_state(self, node: str, state: str) -> dict[str, Any]:
        return self.execute_node_action(node, "led_control", "set_led_state", {"state": state})

    def set_ws2812_effect(
        self,
        node: str,
        effect: str,
        *,
        speed_ms: Optional[int] = None,
        brightness: Optional[int] = None,
        hue: Optional[int] = None,
        confirmed: bool = False,
    ) -> dict[str, Any]:
        parameters: dict[str, Any] = {"effect": effect}
        if speed_ms is not None:
            parameters["speed_ms"] = speed_ms
        if brightness is not None:
            parameters["brightness"] = brightness
        if hue is not None:
            parameters["hue"] = hue
        return self.execute_node_action(
            node,
            "ws2812_control",
            "set_ws2812_effect",
            parameters,
            confirmed=confirmed,
        )

    def execute_node_action(
        self,
        node: str,
        capability_id: str,
        action_name: str,
        parameters: Optional[Mapping[str, Any]] = None,
        *,
        confirmed: bool = False,
    ) -> dict[str, Any]:
        resolved = self._require_node(node)
        capability = CAPABILITY_REGISTRY.get(capability_id)
        if capability is None:
            raise ValueError(f"Unknown capability '{capability_id}'")

        action = capability.get_action(action_name)
        if action is None:
            raise ValueError(f"Capability '{capability_id}' does not define action '{action_name}'")

        normalized_parameters = dict(parameters or {})
        guard_result = self.guard.validate(resolved, action, normalized_parameters, confirmed=confirmed)
        if not guard_result.allowed:
            raise ValueError("; ".join(guard_result.errors))

        execution = self.system_model.create_execution(resolved.node_id, action, normalized_parameters)
        payload = self._build_payload(action, normalized_parameters)
        payload_text = json.dumps(payload, separators=(",", ":"))

        if self.publisher is None:
            execution.transition(LifecycleStage.DISPATCHED)
        else:
            try:
                self.publisher.publish_command(
                    action.subject,
                    payload_text,
                    qos=0,
                    retain=False,
                    timeout=action.default_timeout_s,
                )
                execution.transition(LifecycleStage.DISPATCHED)
            except Exception as exc:
                execution.transition(LifecycleStage.FAILED, error=str(exc))
                raise

        return {
            "execution": execution.to_dict(),
            "guard_warnings": list(guard_result.warnings),
            "payload": payload,
        }

    def diagnose_node(self, node: str, *, stale_after_ms: int = 30000) -> dict[str, Any]:
        resolved = self._require_node(node)
        now_ms = int(time.time() * 1000)
        issues: list[str] = []
        warnings: list[str] = []

        if resolved.state.online is not True:
            issues.append("node is offline or has not reported online status")
        if resolved.state.last_status_envelope is None:
            warnings.append("node has no status envelope yet")
        if {"pir_motion", "environment_sensing", "imu_sensing"} & resolved.capability_ids:
            if resolved.state.last_sensor_envelope is None:
                warnings.append("node has no sensor envelope yet")
        if resolved.last_seen_ms is not None and now_ms - resolved.last_seen_ms > stale_after_ms:
            warnings.append("node telemetry is stale")

        for execution_id in resolved.recent_actions:
            execution = self.system_model.executions.get(execution_id)
            if execution is None:
                continue
            if execution.lifecycle == LifecycleStage.TIMED_OUT:
                issues.append(f"action {execution.action_name} timed out")
            elif execution.lifecycle == LifecycleStage.FAILED:
                issues.append(f"action {execution.action_name} failed: {execution.error}")

        return {
            "node": resolved.to_summary(),
            "issues": issues,
            "warnings": warnings,
        }

    def find_offline_nodes(self) -> list[dict[str, Any]]:
        return [node.to_summary() for node in self.system_model.nodes.values() if node.state.online is False]

    def find_abnormal_nodes(self, *, stale_after_ms: int = 30000) -> list[dict[str, Any]]:
        abnormal: list[dict[str, Any]] = []
        for node in self.system_model.nodes.values():
            diagnosis = self.diagnose_node(node.node_id, stale_after_ms=stale_after_ms)
            if diagnosis["issues"] or diagnosis["warnings"]:
                abnormal.append(diagnosis)
        return abnormal

    def _require_node(self, identifier: str) -> NodeRecord:
        resolved = self.system_model.resolve_node(identifier)
        if resolved is None:
            raise ValueError(f"Unknown node '{identifier}'")
        self.system_model.memory.remember_node(resolved.node_id)
        return resolved

    @staticmethod
    def _build_payload(action: ActionSpec, parameters: Mapping[str, Any]) -> dict[str, Any]:
        if action.action_name == "request_info":
            return {"request": "info"}
        if action.action_name == "set_led_state":
            return {"led": parameters["state"]}
        if action.action_name == "set_ws2812_effect":
            payload = {"effect": parameters["effect"]}
            for key in ("speed_ms", "brightness", "hue"):
                if key in parameters:
                    payload[key] = parameters[key]
            return payload
        return dict(parameters)


__all__ = [
    "ActionExecution",
    "ActionGuard",
    "ActionGuardResult",
    "ActionParameterSpec",
    "ActionSpec",
    "CAPABILITY_REGISTRY",
    "CapabilityCard",
    "DEFAULT_HARDWARE_PROMPT_RULES",
    "HardwareAgentTools",
    "HardwareContextMemory",
    "HardwareSystemModel",
    "LifecycleStage",
    "NodeRecord",
    "NodeState",
    "RiskLevel",
]
