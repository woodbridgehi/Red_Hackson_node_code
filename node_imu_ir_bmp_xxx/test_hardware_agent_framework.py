import json
import unittest

from hardware_agent_framework import (
    CAPABILITY_REGISTRY,
    HardwareAgentTools,
    HardwareSystemModel,
    LifecycleStage,
)


class FakePublisher:
    def __init__(self) -> None:
        self.commands = []

    def publish_command(self, subject: str, payload: str, qos: int = 0, retain: bool = False, timeout: float = 5.0) -> str:
        self.commands.append(
            {
                "subject": subject,
                "payload": payload,
                "qos": qos,
                "retain": retain,
                "timeout": timeout,
            }
        )
        return f"aihub/cmd/test_node/{subject}"


class HardwareAgentFrameworkTests(unittest.TestCase):
    def setUp(self) -> None:
        self.system = HardwareSystemModel()
        self.publisher = FakePublisher()
        self.tools = HardwareAgentTools(system_model=self.system, publisher=self.publisher)
        self.system.register_node("led_123abc", node_type="led", aliases=["living-room-light"], groups=["demo"])
        self.system.ingest_message(
            "aihub/status/led_123abc/online",
            json.dumps(
                {
                    "v": 1,
                    "ts": 1744000000000,
                    "node_id": "led_123abc",
                    "type": "online",
                    "payload": {
                        "node_type": "led",
                        "fw_version": "0.1.0",
                        "ws2812": {
                            "enabled": True,
                            "ready": True,
                            "effect": "status",
                        },
                    },
                }
            ),
        )
        self.system.ingest_message(
            "aihub/sensor/led_123abc/data",
            json.dumps(
                {
                    "v": 1,
                    "ts": 1744000005000,
                    "node_id": "led_123abc",
                    "type": "sensor_data",
                    "payload": {"sensor": "led", "state": "off", "pin": 8},
                }
            ),
        )

    def test_capability_cards_include_dynamic_ws2812(self) -> None:
        capability_ids = {card["capability_id"] for card in self.tools.get_node_capabilities("living-room-light")}
        self.assertIn("device_info", capability_ids)
        self.assertIn("led_control", capability_ids)
        self.assertIn("ws2812_control", capability_ids)

    def test_guard_blocks_invalid_ws2812_brightness(self) -> None:
        with self.assertRaisesRegex(ValueError, "brightness"):
            self.tools.set_ws2812_effect("led_123abc", "rainbow", brightness=999)

    def test_led_action_dispatch_and_response_lifecycle(self) -> None:
        result = self.tools.set_led_state("living-room-light", "on")
        execution_id = result["execution"]["execution_id"]
        execution = self.system.executions[execution_id]
        self.assertEqual(execution.lifecycle, LifecycleStage.DISPATCHED)
        self.assertEqual(self.publisher.commands[-1]["subject"], "led")
        self.assertEqual(json.loads(self.publisher.commands[-1]["payload"]), {"led": "on"})

        self.system.ingest_message(
            "aihub/resp/led_123abc/led",
            json.dumps(
                {
                    "v": 1,
                    "ts": 1744000009000,
                    "node_id": "led_123abc",
                    "type": "command_result",
                    "payload": {"result": "ok", "state": "on", "pin": 8},
                }
            ),
        )
        self.assertEqual(execution.lifecycle, LifecycleStage.COMPLETED)

    def test_offline_node_is_rejected_for_control(self) -> None:
        self.system.register_node("pir_deadbe", node_type="pir")
        self.system.ingest_message(
            "aihub/status/pir_deadbe/offline",
            json.dumps(
                {
                    "v": 1,
                    "ts": 1744000010000,
                    "node_id": "pir_deadbe",
                    "type": "offline",
                    "payload": {"reason": "lwt"},
                }
            ),
        )

        with self.assertRaisesRegex(ValueError, "not online"):
            self.tools.request_node_info("pir_deadbe")

    def test_tool_schema_exposes_semantic_actions(self) -> None:
        schema_names = {schema["name"] for schema in self.tools.tool_schemas()}
        self.assertIn("list_nodes", schema_names)
        self.assertIn("execute_node_action", schema_names)
        self.assertIn("get_node_capabilities", schema_names)

    def test_registry_matches_current_profiles(self) -> None:
        self.assertIn("led_control", CAPABILITY_REGISTRY)
        self.assertIn("imu_sensing", CAPABILITY_REGISTRY)


if __name__ == "__main__":
    unittest.main()
