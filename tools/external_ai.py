#!/usr/bin/env python3
"""Local companion for the mugen-unleashed external AI controller.

The engine sends 66-byte observation datagrams over loopback UDP and accepts
26-byte action datagrams with a full held-button mask. The default policy is
an offline scripted controller; --policy deepseek only chooses a coarse tactic
(approach, guard, attack, retreat, idle), while this local controller times
the actual buttons and never executes provider text.
"""
import argparse
from collections import deque
import errno
import json
import os
import socket
import ssl
import struct
import sys
import threading
import time
import urllib.error
import urllib.request

DEFAULT_PORT = 8765
OBSERVATION_FORMAT = "!4sBBHQQBbHH9i"
ACTION_FORMAT = "!4sBBHQQH"
OBSERVATION_SIZE = 66
ACTION_SIZE = 26
MAGIC = b"MEAI"
VERSION = 1
TYPE_OBSERVATION = 1
TYPE_ACTION = 2

MASK_UP = 0x0001
MASK_DOWN = 0x0002
MASK_LEFT = 0x0004
MASK_RIGHT = 0x0008
MASK_A = 0x0010
MASK_B = 0x0020
MASK_C = 0x0040
MASK_X = 0x0080
MASK_Y = 0x0100
MASK_Z = 0x0200
MASK_ALL = 0x03FF

FLAG_SELF_CTRL = 0x0001
FLAG_OPP_CTRL = 0x0002

TACTICS = ("approach", "guard", "attack", "retreat", "idle")
DEEPSEEK_URL = "https://api.deepseek.com/chat/completions"
MAX_RESPONSE_BYTES = 16384


class Observation:
    __slots__ = (
        "_header", "epoch", "tick", "slot", "facing", "flags", "applied_mask", "dx", "dy",
        "self_life", "self_max_life", "opp_life", "opp_max_life", "self_power",
        "self_state", "opp_state",
    )

    def __init__(self, fields):
        (magic, version, typ, total, self.epoch, self.tick, self.slot, self.facing,
         self.flags, self.applied_mask) = fields[:10]
        (self.dx, self.dy, self.self_life, self.self_max_life, self.opp_life,
         self.opp_max_life, self.self_power, self.self_state, self.opp_state) = fields[10:]
        self._header = (magic, version, typ, total)

    def valid(self):
        magic, version, typ, total = self._header
        if magic != MAGIC or version != VERSION or typ != TYPE_OBSERVATION or total != OBSERVATION_SIZE:
            return False
        if self.slot not in (1, 2) or self.facing not in (-1, 1):
            return False
        if self.flags & ~(FLAG_SELF_CTRL | FLAG_OPP_CTRL):
            return False
        return mask_valid(self.applied_mask)

    def __repr__(self):
        return ("Observation(epoch=%d tick=%d slot=%d facing=%d dx=%d dy=%d "
                "self_life=%d opp_life=%d applied=0x%04x)" %
                (self.epoch, self.tick, self.slot, self.facing, self.dx, self.dy,
                 self.self_life, self.opp_life, self.applied_mask))


def mask_valid(mask):
    if not isinstance(mask, int) or mask < 0 or mask > MASK_ALL:
        return False
    if (mask & MASK_LEFT) and (mask & MASK_RIGHT):
        return False
    if (mask & MASK_UP) and (mask & MASK_DOWN):
        return False
    return True


def parse_observation(data):
    if len(data) != OBSERVATION_SIZE:
        return None
    try:
        fields = struct.unpack(OBSERVATION_FORMAT, data)
    except struct.error:
        return None
    obs = Observation(fields)
    if not obs.valid():
        return None
    return obs


def pack_action(epoch, tick, mask):
    if not mask_valid(mask):
        raise ValueError("invalid action mask")
    if epoch < 0 or epoch > 0xFFFFFFFFFFFFFFFF or tick < 0 or tick > 0xFFFFFFFFFFFFFFFF:
        raise ValueError("epoch or tick out of range")
    return struct.pack(ACTION_FORMAT, MAGIC, VERSION, TYPE_ACTION, ACTION_SIZE, epoch, tick, mask)


def toward_mask(obs):
    if obs.dx > 0:
        return MASK_RIGHT
    if obs.dx < 0:
        return MASK_LEFT
    return 0


def away_mask(obs):
    if obs.dx > 0:
        return MASK_LEFT
    if obs.dx < 0:
        return MASK_RIGHT
    return 0


class ScriptedPolicy:
    """Offline deterministic policy; no network or credentials."""

    def __init__(self, close_range=60):
        self.close_range = close_range

    def choose(self, obs, now=None):
        if obs.opp_life <= 0 or obs.self_life <= 0:
            return "idle"
        dist = abs(obs.dx)
        if dist > self.close_range:
            return "approach"
        # Exercise the other two tactics periodically while close, then attack.
        phase = obs.tick % 240
        if 180 <= phase < 192:
            return "guard"
        if 192 <= phase < 204:
            return "retreat"
        return "attack"


class LocalController:
    """Turns a tactic into complete masks, waiting for applied-mask feedback."""

    def __init__(self, log_event=None):
        self.log_event = log_event
        self.reset_session(None)

    def reset_session(self, session_key):
        self.session = session_key
        self.last_tick = None
        self.desired = 0
        self.steps = deque()
        self.started = False
        self.tactic = None

    def _choose(self, policy, obs, now):
        tactic = policy.choose(obs, now)
        if tactic not in TACTICS:
            tactic = "idle"
        if tactic != self.tactic:
            self.tactic = tactic
            if self.log_event:
                self.log_event("tactic", tactic=tactic, epoch=obs.epoch, tick=obs.tick)
        return tactic

    def _queue_tactic(self, tactic, obs):
        if tactic == "approach":
            self.steps.append(toward_mask(obs))
        elif tactic == "guard":
            self.steps.append(away_mask(obs))
        elif tactic == "retreat":
            self.steps.append(away_mask(obs))
        elif tactic == "attack":
            self.steps.extend((MASK_X, 0, 0))
        else:
            self.steps.append(0)

    def step(self, obs, session_key, now, policy):
        new_session = self.session != session_key
        gap = (not new_session and self.last_tick is not None and obs.tick != self.last_tick + 1)
        if new_session or gap:
            self.reset_session(session_key)
            if self.log_event:
                self.log_event("session", epoch=obs.epoch, tick=obs.tick)
        self.last_tick = obs.tick

        if not self.started:
            if obs.applied_mask != 0:
                self.desired = 0
            else:
                self.started = True
                tactic = self._choose(policy, obs, now)
                self._queue_tactic(tactic, obs)
                self.desired = self.steps.popleft() if self.steps else 0
        elif obs.applied_mask == self.desired:
            if self.steps:
                self.desired = self.steps.popleft()
            else:
                tactic = self._choose(policy, obs, now)
                self._queue_tactic(tactic, obs)
                self.desired = self.steps.popleft() if self.steps else 0
        else:
            # The previous full mask has not reached the engine yet; keep asking
            # for the same full mask instead of replaying later transitions.
            pass
        return pack_action(obs.epoch, obs.tick, self.desired)


def format_observation(obs):
    return ("slot=%d facing=%d self_ctrl=%d opp_ctrl=%d dx=%d dy=%d "
            "self_life=%d self_max_life=%d opp_life=%d opp_max_life=%d "
            "self_power=%d self_state=%d opp_state=%d" %
            (obs.slot, obs.facing, 1 if obs.flags & FLAG_SELF_CTRL else 0,
             1 if obs.flags & FLAG_OPP_CTRL else 0, obs.dx, obs.dy,
             obs.self_life, obs.self_max_life, obs.opp_life, obs.opp_max_life,
             obs.self_power, obs.self_state, obs.opp_state))


class NoRedirectHandler(urllib.request.HTTPRedirectHandler):
    """Refuse redirects rather than following an API response elsewhere."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        url = req.full_url if req is not None else DEEPSEEK_URL
        raise urllib.error.HTTPError(url, code, "redirect not allowed", headers, fp)


def _default_opener():
    context = ssl.create_default_context()
    return urllib.request.build_opener(NoRedirectHandler(), urllib.request.HTTPSHandler(context=context))


def build_deepseek_request(api_key, model, obs):
    payload = {
        "model": model,
        "messages": [
            {
                "role": "system",
                "content": ("Choose exactly one tactic for a fighting game bot. "
                            "Reply with one word and nothing else. Allowed: "
                            "approach, guard, attack, retreat, idle."),
            },
            {"role": "user", "content": format_observation(obs)},
        ],
        "temperature": 0,
        "max_tokens": 8,
        "stream": False,
    }
    body = json.dumps(payload, separators=(",", ":")).encode("utf-8")
    return urllib.request.Request(
        DEEPSEEK_URL, data=body, method="POST",
        headers={"Content-Type": "application/json", "Authorization": "Bearer " + api_key},
    )


def parse_deepseek_reply(data):
    try:
        obj = json.loads(data.decode("utf-8"))
        content = obj["choices"][0]["message"]["content"]
    except (UnicodeDecodeError, ValueError, KeyError, IndexError, TypeError):
        return None
    if not isinstance(content, str):
        return None
    tactic = content.strip().lower()
    return tactic if tactic in TACTICS else None


def request_deepseek(api_key, model, obs, opener=None, timeout=2.0):
    """One HTTPS request; returns (tactic, concise_error). Never logs secrets."""
    if not api_key or not model:
        return None, "missing credentials"
    req = build_deepseek_request(api_key, model, obs)
    if opener is None:
        opener = _default_opener()
    response = None
    try:
        response = opener.open(req, timeout=timeout)
        data = response.read(MAX_RESPONSE_BYTES + 1)
        if len(data) > MAX_RESPONSE_BYTES:
            return None, "response too large"
        tactic = parse_deepseek_reply(data)
        if tactic is None:
            return None, "invalid response"
        return tactic, None
    except urllib.error.HTTPError as exc:
        response = exc  # HTTP errors can own an open response body too.
        return None, "HTTP %d" % exc.code
    except (socket.timeout, TimeoutError):
        return None, "timeout"
    except (urllib.error.URLError, OSError, ssl.SSLError) as exc:
        if isinstance(exc, urllib.error.URLError) and isinstance(exc.reason, (socket.timeout, TimeoutError)):
            return None, "timeout"
        return None, "network error"
    finally:
        if response is not None and hasattr(response, "close"):
            try:
                response.close()
            except OSError:
                pass


class DeepSeekPolicy:
    """Single-outstanding-request tactic adapter with rate limit and backoff."""

    def __init__(self, api_key, model, request_fn=None, log_event=None):
        self.api_key = api_key
        self.model = model
        self.request_fn = request_fn or (lambda key, model, obs: request_deepseek(key, model, obs))
        self.log_event = log_event
        self.enabled = bool(api_key and model)
        self.lock = threading.RLock()
        self.cond = threading.Condition(self.lock)
        self.session_key = None
        self.latest_obs = None
        self.latest_obs_time = None
        self.pending = None
        self.next_request_at = 0.0
        self.backoff = 2.0
        self.last_failure = None
        self.tactic = None
        self.tactic_until = 0.0
        self.tactic_session = None
        self.tactic_epoch = None
        self.stop = False
        self.worker = None

    def observe(self, obs, session_key, now):
        with self.lock:
            if session_key != self.session_key or (self.tactic_epoch is not None and obs.epoch != self.tactic_epoch):
                if session_key != self.session_key:
                    self.tactic = None
                self.session_key = session_key
            if self.latest_obs is not None and self.latest_obs.epoch == obs.epoch:
                if obs.tick != self.latest_obs.tick + 1:
                    # A gap in observations discards the local tactic window.
                    self.tactic = None
            self.latest_obs = obs
            self.latest_obs_time = now
            self.cond.notify_all()

    def tactic_for(self, obs, session_key, now):
        with self.lock:
            if (self.enabled and self.tactic is not None and self.tactic_until >= now and
                    self.tactic_session == session_key and self.tactic_epoch == obs.epoch):
                return self.tactic
            return None

    def begin_request(self, now):
        with self.lock:
            if not self.enabled or self.pending is not None or self.latest_obs is None:
                return None
            if self.latest_obs_time is None or now - self.latest_obs_time > 1.0:
                return None
            if now < self.next_request_at:
                return None
            request = (self.latest_obs, self.session_key, now)
            self.pending = request
            return request

    def finish_request(self, request, tactic, error, now):
        with self.lock:
            if self.pending is not request:
                return
            self.pending = None
            obs, session_key, started = request
            if error is None and tactic in TACTICS and session_key == self.session_key and \
                    obs.epoch == self.latest_obs.epoch and now - started <= 3.0:
                self.tactic = tactic
                self.tactic_until = started + 3.0
                self.tactic_session = session_key
                self.tactic_epoch = obs.epoch
                self.backoff = 2.0
                self.next_request_at = max(now, started + 2.0)
                self.last_failure = None
            else:
                failure = error if error is not None else "stale response"
                if failure != self.last_failure:
                    self.last_failure = failure
                    if self.log_event:
                        self.log_event("status", message="deepseek " + failure + "; using scripted fallback")
                self.next_request_at = now + self.backoff
                self.backoff = min(10.0, self.backoff * 2.0)
            self.cond.notify_all()

    def _worker_loop(self):
        while True:
            with self.lock:
                if self.stop:
                    return
                now = time.monotonic()
                if self.pending is not None or not self.enabled or self.latest_obs is None:
                    wait = 0.25
                elif now < self.next_request_at:
                    wait = min(0.25, self.next_request_at - now)
                else:
                    req = self.begin_request(now)
                    if req is None:
                        wait = 0.25
                    else:
                        req = self.pending
                        wait = None
            if wait is not None:
                with self.lock:
                    if self.stop:
                        return
                    self.cond.wait(timeout=wait)
                continue
            obs = req[0]
            tactic = None
            error = None
            try:
                tactic, error = self.request_fn(self.api_key, self.model, obs)
            except Exception:
                tactic, error = None, "provider exception"
            with self.lock:
                self.finish_request(req, tactic, error, time.monotonic())

    def start(self):
        if not self.enabled:
            return False
        if self.worker is None or not self.worker.is_alive():
            self.worker = threading.Thread(target=self._worker_loop, name="deepseek-policy", daemon=True)
            self.worker.start()
        return True

    def stop_worker(self):
        with self.lock:
            self.stop = True
            self.cond.notify_all()


class CombinedPolicy:
    def __init__(self, scripted, deepseek=None, session_key_fn=None):
        self.scripted = scripted
        self.deepseek = deepseek
        self.session_key_fn = session_key_fn or (lambda obs, addr: (addr, obs.epoch))
        self.session_key = None

    def observe(self, obs, addr, now):
        self.session_key = self.session_key_fn(obs, addr)
        if self.deepseek is not None and self.deepseek.enabled:
            self.deepseek.observe(obs, self.session_key, now)

    def choose(self, obs, now):
        if self.deepseek is not None and self.deepseek.enabled and self.session_key is not None:
            tactic = self.deepseek.tactic_for(obs, self.session_key, now)
            if tactic is not None:
                return tactic
        return self.scripted.choose(obs, now)


def make_event_log(path):
    if not path:
        return None
    handle = open(path, "a", encoding="utf-8")

    def emit(event, **fields):
        record = {"time": time.time(), "event": event}
        record.update(fields)
        handle.write(json.dumps(record, sort_keys=True) + "\n")
        handle.flush()

    return emit


def serve(port, policy, log_event=None):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", port))
    controller = LocalController(log_event=log_event)
    last_action = None
    try:
        while True:
            data, addr = sock.recvfrom(256)
            obs = parse_observation(data)
            if obs is None:
                continue
            now = time.monotonic()
            if hasattr(policy, "observe"):
                policy.observe(obs, addr, now)
            packet = controller.step(obs, (addr, obs.epoch), now, policy)
            sock.sendto(packet, addr)
            if log_event and packet != last_action:
                last_action = packet
                log_event("action", epoch=obs.epoch, tick=obs.tick,
                          mask=struct.unpack(ACTION_FORMAT, packet)[6])
    except KeyboardInterrupt:
        pass
    finally:
        sock.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=DEFAULT_PORT,
                        help="loopback UDP port (default %d)" % DEFAULT_PORT)
    parser.add_argument("--policy", choices=("scripted", "deepseek"), default="scripted")
    parser.add_argument("--log", metavar="FILE", help="append transition/action JSON lines")
    args = parser.parse_args(argv)
    if args.port < 1 or args.port > 65535:
        parser.error("--port must be 1..65535")
    log_event = make_event_log(args.log)
    combined = CombinedPolicy(ScriptedPolicy())
    planner = None
    if args.policy == "deepseek":
        api_key = os.environ.get("DEEPSEEK_API_KEY")
        model = os.environ.get("DEEPSEEK_MODEL")
        if not api_key or not model:
            if log_event:
                log_event("status", message="deepseek missing DEEPSEEK_API_KEY or DEEPSEEK_MODEL; using scripted policy")
            else:
                sys.stderr.write("deepseek: missing DEEPSEEK_API_KEY or DEEPSEEK_MODEL; using scripted policy\n")
        else:
            planner = DeepSeekPolicy(api_key, model, log_event=log_event)
            combined.deepseek = planner
            planner.start()
    try:
        serve(args.port, combined, log_event)
    finally:
        if planner is not None:
            planner.stop_worker()
    return 0


if __name__ == "__main__":
    sys.exit(main())
