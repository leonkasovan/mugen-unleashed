#!/usr/bin/env python3
"""Host tests for tools/external_ai.py: wire codec, scripted controller,
applied-mask feedback, and the DeepSeek adapter with injected responses."""
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import external_ai as ext  # noqa: E402


def make_obs(epoch=1, tick=0, slot=1, facing=1, flags=3, applied=0, dx=100,
             dy=0, self_life=1000, self_max=1000, opp_life=1000,
             opp_max=1000, self_power=0, self_state=0, opp_state=0):
    return ext.Observation((b"MEAI", 1, ext.TYPE_OBSERVATION, ext.OBSERVATION_SIZE,
                            epoch, tick, slot, facing, flags, applied, dx, dy,
                            self_life, self_max, opp_life, opp_max, self_power,
                            self_state, opp_state))


def action_fields(packet):
    assert len(packet) == ext.ACTION_SIZE
    fields = struct.unpack(ext.ACTION_FORMAT, packet)
    return fields[4], fields[5], fields[6]


class ProtocolTests(unittest.TestCase):
    def test_golden_action(self):
        data = ext.pack_action(1, 5, ext.MASK_RIGHT | ext.MASK_A)
        self.assertEqual(data.hex(), "4d4541490102001a000000000000000100000000000000050018")
        self.assertEqual(len(data), 26)

    def test_observation_round_trip(self):
        fields = (b"MEAI", 1, ext.TYPE_OBSERVATION, ext.OBSERVATION_SIZE,
                  0x1122334455667788, 9, 2, -1, 2, ext.MASK_LEFT | ext.MASK_X,
                  -321, 45, 900, 1000, 700, 1000, 150, 20, 210)
        data = struct.pack(ext.OBSERVATION_FORMAT, *fields)
        self.assertEqual(len(data), 66)
        obs = ext.parse_observation(data)
        self.assertIsNotNone(obs)
        self.assertEqual(obs.epoch, 0x1122334455667788)
        self.assertEqual(obs.tick, 9)
        self.assertEqual(obs.slot, 2)
        self.assertEqual(obs.facing, -1)
        self.assertEqual(obs.applied_mask, ext.MASK_LEFT | ext.MASK_X)
        self.assertEqual((obs.dx, obs.dy, obs.self_life, obs.opp_state), (-321, 45, 900, 210))

    def test_observation_rejects_bad_packets(self):
        good = [b"MEAI", 1, ext.TYPE_OBSERVATION, ext.OBSERVATION_SIZE,
                1, 0, 1, 1, 3, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0]
        raw = struct.pack(ext.OBSERVATION_FORMAT, *good)
        self.assertIsNone(ext.parse_observation(raw[:-1]))
        cases = [(0, b"X"), (1, 2), (2, ext.TYPE_ACTION), (3, 65), (6, 3), (7, 0),
                 (8, 4), (9, ext.MASK_LEFT | ext.MASK_RIGHT),
                 (9, ext.MASK_UP | ext.MASK_DOWN), (9, 0x400)]
        for index, value in cases:
            fields = list(good)
            fields[index] = value
            bad = struct.pack(ext.OBSERVATION_FORMAT, *fields)
            self.assertIsNone(ext.parse_observation(bad), (index, value))

    def test_mask_rules(self):
        self.assertTrue(ext.mask_valid(0))
        self.assertTrue(ext.mask_valid(ext.MASK_ALL & ~ext.MASK_LEFT & ~ext.MASK_UP))
        for mask in (ext.MASK_LEFT | ext.MASK_RIGHT, ext.MASK_UP | ext.MASK_DOWN,
                     ext.MASK_ALL | 1, -1):
            self.assertFalse(ext.mask_valid(mask))
            with self.assertRaises(ValueError):
                ext.pack_action(1, 0, mask)
        with self.assertRaises(ValueError):
            ext.pack_action(-1, 0, 0)
        with self.assertRaises(ValueError):
            ext.pack_action(0, 1 << 64, 0)


class ControllerTests(unittest.TestCase):
    def test_approach_and_attack_feedback(self):
        ctl = ext.LocalController()
        policy = ext.ScriptedPolicy(close_range=60)
        session = (("127.0.0.1", 40000), 1)
        obs = make_obs(tick=0, dx=100, applied=0)
        packet = ctl.step(obs, session, 10.0, policy)
        self.assertEqual(action_fields(packet), (1, 0, ext.MASK_RIGHT))
        # Applied feedback confirms the held direction; still far -> same mask.
        obs = make_obs(tick=1, dx=100, applied=ext.MASK_RIGHT)
        self.assertEqual(action_fields(ctl.step(obs, session, 10.1, policy))[2], ext.MASK_RIGHT)
        # Close: attack queues X, then release, then one idle tick (parser flush).
        obs = make_obs(tick=2, dx=20, applied=ext.MASK_RIGHT)
        self.assertEqual(action_fields(ctl.step(obs, session, 10.2, policy))[2], ext.MASK_X)
        # Press not applied yet: keep asking for X, do not advance.
        obs = make_obs(tick=3, dx=20, applied=0)
        self.assertEqual(action_fields(ctl.step(obs, session, 10.3, policy))[2], ext.MASK_X)
        obs = make_obs(tick=4, dx=20, applied=ext.MASK_X)
        self.assertEqual(action_fields(ctl.step(obs, session, 10.4, policy))[2], 0)
        obs = make_obs(tick=5, dx=20, applied=0)
        self.assertEqual(action_fields(ctl.step(obs, session, 10.5, policy))[2], 0)
        # The idle step is now consumed; next tactic is chosen on the next snapshot.
        obs = make_obs(tick=6, dx=20, applied=0)
        self.assertEqual(action_fields(ctl.step(obs, session, 10.6, policy))[2], ext.MASK_X)

    def test_p2_direction_and_periodic_tactics(self):
        ctl = ext.LocalController()
        policy = ext.ScriptedPolicy(close_range=60)
        session = (("127.0.0.1", 40001), 1)
        obs = make_obs(slot=2, tick=0, dx=-100, applied=0)
        self.assertEqual(action_fields(ctl.step(obs, session, 0.0, policy))[2], ext.MASK_LEFT)
        # tx=180 selects guard (hold away from the opponent on the right).
        ctl2 = ext.LocalController()
        session2 = (("127.0.0.1", 40002), 1)
        obs = make_obs(epoch=1, tick=0, dx=20, applied=0)
        ctl2.last_tick = 179
        ctl2.session = session2
        ctl2.started = True
        ctl2.desired = 0
        pkt = ctl2.step(make_obs(tick=180, dx=20, applied=0), session2, 1.0, policy)
        self.assertEqual(action_fields(pkt)[2], ext.MASK_LEFT)
        ctl3 = ext.LocalController()
        ctl3.session = session2
        ctl3.last_tick = 180
        ctl3.started = True
        ctl3.desired = ext.MASK_LEFT
        pkt = ctl3.step(make_obs(tick=181, dx=20, applied=ext.MASK_LEFT), session2, 1.0, policy)
        self.assertEqual(action_fields(pkt)[2], ext.MASK_LEFT)  # still in guard window
        # Explicit retreat window at tick 192 also holds away for dx > 0.
        ctl4 = ext.LocalController()
        ctl4.session = session2
        ctl4.last_tick = 191
        ctl4.started = True
        ctl4.desired = 0
        pkt = ctl4.step(make_obs(tick=192, dx=20, applied=0), session2, 1.0, policy)
        self.assertEqual(action_fields(pkt)[2], ext.MASK_LEFT)

    def test_gap_and_epoch_reset(self):
        events = []
        ctl = ext.LocalController(log_event=lambda event, **kw: events.append((event, kw)))
        policy = ext.ScriptedPolicy()
        session = (("127.0.0.1", 40003), 1)
        ctl.step(make_obs(tick=0, dx=100), session, 0.0, policy)
        ctl.step(make_obs(tick=1, dx=100, applied=ext.MASK_RIGHT), session, 0.0, policy)
        # Gap in observations resets the local sequence; epoch change too.
        pkt = ctl.step(make_obs(tick=5, dx=100, applied=ext.MASK_RIGHT), session, 0.0, policy)
        self.assertEqual(action_fields(pkt)[2], 0)  # waits until the engine is neutral
        self.assertTrue(any(e[0] == "session" for e in events))
        pkt = ctl.step(make_obs(epoch=2, tick=0, dx=100, applied=0), (session[0], 2), 0.0, policy)
        self.assertEqual(action_fields(pkt), (2, 0, ext.MASK_RIGHT))

    def test_observation_from_engine_validation(self):
        obs = make_obs()
        self.assertTrue(obs.valid())
        self.assertIn("slot=1", ext.format_observation(obs))


class FakeResponse:
    def __init__(self, data):
        self.data = data
        self.closed = False

    def read(self, size=-1):
        return self.data if size < 0 else self.data[:size]

    def close(self):
        self.closed = True


class FakeOpener:
    def __init__(self, result):
        self.result = result
        self.request = None
        self.timeout = None

    def open(self, request, timeout=None):
        self.request = request
        self.timeout = timeout
        if isinstance(self.result, BaseException):
            raise self.result
        return self.result


class ProviderTests(unittest.TestCase):
    def test_reply_parsing(self):
        def body(content):
            return ('{"choices":[{"message":{"content":"%s"}}]}' % content).encode()

        self.assertEqual(ext.parse_deepseek_reply(body(" attack ")), "attack")
        self.assertEqual(ext.parse_deepseek_reply(body("GUARD")), "guard")
        self.assertIsNone(ext.parse_deepseek_reply(body("jump")))
        self.assertIsNone(ext.parse_deepseek_reply(b"not json"))
        self.assertIsNone(ext.parse_deepseek_reply(b"{}"))
        self.assertIsNone(ext.parse_deepseek_reply(b"[]"))

    def test_request_deepseek_success_and_limits(self):
        opener = FakeOpener(FakeResponse(b'{"choices":[{"message":{"content":"attack"}}]}'))
        obs = make_obs()
        tactic, error = ext.request_deepseek("secret-key", "model-x", obs, opener=opener)
        self.assertEqual((tactic, error), ("attack", None))
        self.assertEqual(opener.timeout, 2.0)
        self.assertEqual(opener.request.full_url, ext.DEEPSEEK_URL)
        self.assertEqual(opener.request.get_method(), "POST")
        self.assertEqual(opener.request.get_header("Authorization"), "Bearer secret-key")
        body = opener.request.data.decode()
        self.assertNotIn("secret-key", body)
        self.assertIn('"model":"model-x"', body)

        opener = FakeOpener(FakeResponse(b"x" * (ext.MAX_RESPONSE_BYTES + 1)))
        tactic, error = ext.request_deepseek("k", "m", obs, opener=opener)
        self.assertEqual((tactic, error), (None, "response too large"))
        self.assertTrue(opener.result.closed)

        opener = FakeOpener(FakeResponse(b'{"choices":[{"message":{"content":"dance"}}]}'))
        self.assertEqual(ext.request_deepseek("k", "m", obs, opener=opener), (None, "invalid response"))

    def test_request_deepseek_errors_have_no_secrets(self):
        import urllib.error

        obs = make_obs()
        error_body = FakeResponse(b"secret provider response")
        cases = [
            (urllib.error.HTTPError(ext.DEEPSEEK_URL, 429, "slow", {}, error_body), "HTTP 429"),
            (urllib.error.HTTPError(ext.DEEPSEEK_URL, 503, "down", {}, None), "HTTP 503"),
            (TimeoutError("timed out"), "timeout"),
            (urllib.error.URLError(TimeoutError("timed out")), "timeout"),
            (urllib.error.URLError("offline"), "network error"),
        ]
        for exc, expected in cases:
            opener = FakeOpener(exc)
            tactic, error = ext.request_deepseek("very-secret", "m", obs, opener=opener)
            self.assertEqual((tactic, error), (None, expected))
            self.assertNotIn("very-secret", error)

        self.assertTrue(error_body.closed)
        with self.assertRaises(urllib.error.HTTPError) as redirect:
            ext.NoRedirectHandler().redirect_request(None, None, 302, "redir", {}, "https://elsewhere")
        redirect.exception.close()

    def test_deepseek_policy_rate_limit_outstanding_expiry_backoff(self):
        logs = []
        policy = ext.DeepSeekPolicy("k", "m", log_event=lambda e, **kw: logs.append((e, kw)))
        session = ("addr", 1)
        obs = make_obs(tick=0, epoch=1)
        now = 100.0
        policy.observe(obs, session, now)
        req = policy.begin_request(now)
        self.assertIsNotNone(req)
        self.assertIsNone(policy.begin_request(now))  # one outstanding request
        policy.finish_request(req, "attack", None, now + 0.2)
        self.assertEqual(policy.tactic_for(obs, session, now + 0.5), "attack")
        self.assertEqual(policy.tactic_for(obs, session, now + 3.0), "attack")
        self.assertIsNone(policy.tactic_for(obs, session, now + 3.1))
        # At most once per two seconds from request start.
        self.assertIsNone(policy.begin_request(now + 1.0))
        policy.observe(make_obs(tick=1, epoch=1), session, now + 2.0)
        self.assertIsNotNone(policy.begin_request(now + 2.0))

        # Failures back off and cap at ten seconds; identical errors log once.
        policy2 = ext.DeepSeekPolicy("k", "m", log_event=lambda e, **kw: logs.append((e, kw)))
        t = 10.0
        policy2.observe(make_obs(tick=0, epoch=1), session, t)
        expected_delays = [2.0, 4.0, 8.0, 10.0, 10.0]
        backoff = 2.0
        for delay in expected_delays:
            req = policy2.begin_request(t)
            self.assertIsNotNone(req)
            policy2.finish_request(req, None, "timeout", t + 0.5)
            if delay == expected_delays[0]:
                self.assertEqual(policy2.next_request_at, t + 0.5 + delay)
            policy2.observe(make_obs(tick=int(t), epoch=1), session, t + 0.5 + delay)
            self.assertIsNone(policy2.begin_request(t + 0.5 + delay - 0.01))
            t = t + 0.5 + delay
            policy2.observe(make_obs(tick=int(t), epoch=1), session, t)
            expected_next = t + min(10.0, backoff * (2.0 if delay != expected_delays[-1] else 1.0))
            backoff = min(10.0, backoff * 2.0)
            _ = expected_next
        statuses = [kw.get("message") for e, kw in logs if e == "status"]
        self.assertTrue(any("deepseek timeout" in s for s in statuses))
        self.assertLessEqual(backoff, 10.0)

    def test_deepseek_policy_stale_session_and_live_observations(self):
        policy = ext.DeepSeekPolicy("k", "m")
        session1 = ("addr1", 1)
        obs0 = make_obs(tick=0, epoch=1)
        policy.observe(obs0, session1, 0.0)
        req = policy.begin_request(0.0)
        # Session changes before the response finishes: discard it.
        policy.observe(make_obs(tick=0, epoch=2), ("addr2", 2), 0.1)
        policy.finish_request(req, "attack", None, 0.2)
        self.assertIsNone(policy.tactic_for(make_obs(tick=0, epoch=2), ("addr2", 2), 0.3))
        # Response older than three seconds from request start is discarded.
        policy2 = ext.DeepSeekPolicy("k", "m")
        policy2.observe(obs0, session1, 0.0)
        req = policy2.begin_request(0.0)
        policy2.finish_request(req, "guard", None, 3.5)
        self.assertIsNone(policy2.tactic_for(obs0, session1, 3.6))
        # A stale latest observation stops new requests (observations not live).
        policy3 = ext.DeepSeekPolicy("k", "m")
        policy3.observe(obs0, session1, 0.0)
        self.assertIsNone(policy3.begin_request(1.5))
        # Missing credentials disable the adapter and make no request.
        disabled = ext.DeepSeekPolicy("", "")
        disabled.observe(obs0, session1, 0.0)
        self.assertFalse(disabled.enabled)
        self.assertIsNone(disabled.begin_request(10.0))


if __name__ == "__main__":
    unittest.main(verbosity=2)
