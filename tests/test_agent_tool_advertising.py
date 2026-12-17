from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


class AgentToolAdvertisingTest(unittest.TestCase):
    def test_confirmation_tools_need_a_confirmation_callback(self):
        source = (ROOT / "src/services/solar_os_agent_tools.c").read_text(encoding="utf-8")
        collect = source.split("size_t solar_os_agent_tools_collect(", 1)[1].split(
            "size_t solar_os_agent_tools_count(void)", 1
        )[0]
        self.assertIn("request != NULL && request->confirm_tool != NULL", collect)
        self.assertIn("decision == SOLAR_OS_AGENT_TOOL_POLICY_CONFIRM_ONCE &&", collect)
        self.assertIn("!can_confirm", collect)
        self.assertIn("decision == SOLAR_OS_AGENT_TOOL_POLICY_DENY", collect)

    def test_script_requests_have_no_confirmation_callback(self):
        source = (ROOT / "src/services/solar_os_script_agent.c").read_text(encoding="utf-8")
        self.assertNotIn("confirm_tool", source)


if __name__ == "__main__":
    unittest.main()
