"""Unit tests for deploy/netmuxd_watchdog.py. Run from the repository root:

    python3 -m unittest discover -s deploy/tests
"""

import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import netmuxd_watchdog as watchdog  # noqa: E402

UDID = "00008110-001A2B3C4D5E6F70"
ROW = ("=;wlan0;IPv4;2a\\05894@fe80\\058\\0581-supportsRP-26;_apple-mobdev2._tcp;local;"
       "iPhone-Test.local;192.168.1.50;32498;\"identifier=797DAD93\"")


def fake(rc, out):
    return lambda cmd, **kwargs: (rc, out)


def stale(state, now, times):
    """Feed `times` stale checks (phone advertised, no device), one a minute; return state and actions."""
    actions = []
    for i in range(times):
        state, action = watchdog.decide(state, True, [], now + 60 * i)
        actions.append(action)
    return state, actions


class Inputs(unittest.TestCase):
    def test_advertised_phone(self):
        self.assertTrue(watchdog.phone_advertised("", fake(0, ROW)))

    def test_host_filter(self):
        self.assertTrue(watchdog.phone_advertised("iphone-test.local", fake(0, ROW)))
        self.assertFalse(watchdog.phone_advertised("other.local", fake(0, ROW)))

    def test_avahi_failure_is_unknown(self):
        self.assertIsNone(watchdog.phone_advertised("", fake(None, "avahi-browse is not installed")))
        self.assertIsNone(watchdog.phone_advertised("", fake(1, "Failed to create client object")))

    def test_netmuxd_devices(self):
        self.assertEqual(watchdog.netmuxd_devices("127.0.0.1:27015", fake(0, UDID + " (Network)\n")), [UDID])
        self.assertEqual(watchdog.netmuxd_devices("127.0.0.1:27015", fake(0, "")), [])

    def test_netmuxd_not_answering_is_unknown(self):
        out = "ERROR: Unable to retrieve device list!"
        self.assertIsNone(watchdog.netmuxd_devices("127.0.0.1:27015", fake(255, out)))
        self.assertIsNone(watchdog.netmuxd_devices("127.0.0.1:27015", fake(0, out)))


class Decide(unittest.TestCase):
    def test_restart_after_three_stale_checks(self):
        state, actions = stale({}, 10_000, 3)
        self.assertEqual(actions, [None, None, "restart"])
        self.assertTrue(state["pending"])

    def test_no_restart_while_phone_listed_or_not_advertised(self):
        for advertised, devices in ((True, [UDID]), (False, []), (True, None), (None, [])):
            state, actions = {}, []
            for i in range(5):
                state, action = watchdog.decide(state, advertised, devices, 10_000 + 60 * i)
                actions.append(action)
            self.assertEqual(actions, [None] * 5, (advertised, devices))

    def test_streak_resets_when_phone_comes_back(self):
        state, _ = stale({}, 10_000, 2)
        state, action = watchdog.decide(state, True, [UDID], 10_120)
        self.assertIsNone(action)
        state, actions = stale(state, 10_180, 2)
        self.assertEqual(actions, [None, None])

    def test_backoff_doubles_while_restarts_bring_nothing_back(self):
        state, actions = stale({}, 10_000, 3)  # first restart at 10_120
        self.assertEqual(actions[-1], "restart")
        state, actions = stale(state, 10_180, 9)  # 10 min not over yet
        self.assertNotIn("restart", actions)
        state, actions = stale(state, 10_720, 3)  # 10 min after the first restart; still stale
        self.assertEqual(actions, ["restart", None, None])
        self.assertEqual(state["interval"], 1200)
        state, actions = stale(state, 10_840, 18)  # the next 18 min: no restart yet
        self.assertNotIn("restart", actions)
        state, action = watchdog.decide(state, True, [], 11_920)  # 20 min after the second restart
        self.assertEqual((action, state["interval"]), ("restart", 2400))

    def test_backoff_has_a_ceiling(self):
        state = {"pending": True, "interval": watchdog.MAX_INTERVAL, "last_restart": 0}
        state, actions = stale(state, 100_000, 3)
        self.assertEqual(actions[-1], "restart")
        self.assertEqual(state["interval"], watchdog.MAX_INTERVAL)

    def test_recovery_after_restart_resets_backoff(self):
        state, _ = stale({"pending": True, "interval": 2400, "last_restart": 0}, 100_000, 3)
        state, action = watchdog.decide(state, True, [UDID], 100_300)
        self.assertEqual(action, "recovered")
        self.assertEqual((state["interval"], state["pending"]), (600, False))
        state, action = watchdog.decide(state, True, [UDID], 100_360)
        self.assertIsNone(action)


class StateFile(unittest.TestCase):
    def test_missing_or_broken_state_starts_fresh(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "state.json")
            self.assertEqual(watchdog.load(path), {})
            with open(path, "w") as handle:
                handle.write("not json")
            self.assertEqual(watchdog.load(path), {})
            watchdog.save(path, {"streak": 2})
            self.assertEqual(watchdog.load(path), {"streak": 2})


if __name__ == "__main__":
    unittest.main()
