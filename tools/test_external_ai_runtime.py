#!/usr/bin/env python3
"""Runtime qualification for the external AI controller.

Requires the --wrap=Round_Tick test binary built by
tools/test_external_ai_runtime.sh. Creates scratch game trees under --out (not
install/), removes the project ShaderSet test [Statedef -1] from the scratch
copy of kfm.cns, and never modifies the shared install tree.
"""
import argparse
import csv
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KFM_CNS_TINT = re.compile(
    r"(?ms)^\[Statedef -1\]\s+\[State -1, Tint\]\s+type = ShaderSet.*?param15 = 0\.7\s*\n")


def fail(message):
    raise RuntimeError(message)


def free_udp_port():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    return port


def prepare_game(game, slot, port):
    shutil.copytree(ROOT / "install", game)
    cns = game / "chars/kfm/kfm.cns"
    text = cns.read_text(encoding="utf-8-sig")
    text, count = KFM_CNS_TINT.subn("", text, count=1)
    if count == 1:
        cns.write_text(text, encoding="utf-8")
    cfg = game / "data/mugen.cfg"
    text = cfg.read_text(encoding="utf-8-sig")
    text = re.sub(r"(?mi)^RenderMode\s*=.*$", "RenderMode = System", text, count=1)
    # The fixture only loads two known fighters; background precaching is not under test.
    text = re.sub(r"(?mi)^Precache\s*=.*$", "Precache = 0", text, count=1)
    text = re.sub(r"(?ms)^\[ExternalAI\].*?(?=^\[|\Z)", "", text)
    if slot:
        text += "\n[ExternalAI]\nPlayer = %d\nEndpoint = 127.0.0.1:%d\n" % (slot, port)
    else:
        text += "\n[ExternalAI]\nPlayer = 0\n"
    cfg.write_text(text, encoding="utf-8")
    for name in ("mugen.log", "ext-trace.csv"):
        (game / name).unlink(missing_ok=True)
    for image in game.glob("mugen*.png"):
        image.unlink()


def engine_env(extra):
    env = dict(os.environ)
    env.pop("SDL_VIDEODRIVER", None)
    if sys.platform.startswith("linux"):
        env["SDL_VIDEODRIVER"] = "offscreen"
    env["SDL_AUDIODRIVER"] = "dummy"
    env.update(extra)
    return env


def run_engine(binary, game, args, extra_env, timeout, label):
    started = time.time()
    proc = subprocess.Popen([str(binary)] + args, cwd=str(game), env=engine_env(extra_env),
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        out, _ = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, _ = proc.communicate()
        status = "timed out"
    else:
        status = f"exited with code {proc.returncode}"
    log = (game / "mugen.log").read_text(errors="replace") if (game / "mugen.log").exists() else ""
    if proc.returncode != 0 or "Successful program termination." not in log:
        fail("%s %s after %.1fs\nlog tail:\n%s\nstdout:\n%s" %
             (label, status, time.time() - started, "\n".join(log.splitlines()[-30:]), out[-2000:]))
    return log, out


def read_trace(path):
    with path.open(newline="", encoding="utf-8") as handle:
        return list(csv.DictReader(handle))


def run_parity_once(binary, work, mode, slot):
    with tempfile.TemporaryDirectory(prefix="parity-%s-" % mode, dir=str(work)) as td:
        game = Path(td) / "game"
        prepare_game(game, slot, 1)
        trace = Path(td) / "trace.csv"
        env = {
            "MUGEN_EXT_AI_TEST_MODE": mode,
            "MUGEN_EXT_AI_TEST_SLOT": "1",
            "MUGEN_EXT_AI_TEST_TICKS": "175",
            "MUGEN_EXT_AI_TRACE": str(trace),
        }
        args = ["-nosound", "-p1", "kfm", "-p2", "kfm", "-s", "kfm", "-rounds", "1",
                "-sessionseed", "424242", "-p1.ai", "0", "-p2.ai", "0"]
        log, _ = run_engine(binary, game, args, env, 30, "parity-" + mode)
        if mode == "scripted":
            if "ExternalAI: P1 external control active" not in log:
                fail("scripted producer did not claim P1:\n" + log[-2000:])
            if "companion responsive" in log:
                fail("scripted producer unexpectedly used a companion:\n" + log[-2000:])
        elif "ExternalAI:" in log:
            fail("human parity run unexpectedly enabled the external AI:\n" + log[-2000:])
        rows = read_trace(trace)
        if not rows:
            fail("empty trace for " + mode)
        return trace.read_text(encoding="utf-8").splitlines(), rows


def run_parity(binary, work):
    scripted_lines, scripted_rows = run_parity_once(binary, work, "scripted", 1)
    human_lines, _ = run_parity_once(binary, work, "human", None)
    # The trace carries the session epoch, which rotates on every invalidation.
    # One non-zero value means the scripted slot held a single continuous
    # session; zero throughout means it never became eligible.
    epochs = {int(row["epoch"]) for row in scripted_rows if int(row["epoch"]) != 0}
    if len(epochs) != 1:
        fail("scripted parity run was not one continuous session (epochs %s)" % sorted(epochs))
    if len(scripted_lines) != len(human_lines):
        fail("parity trace length differs: scripted=%d human=%d" %
             (len(scripted_lines), len(human_lines)))
    # The epoch column is per-session bookkeeping, not engine behaviour: the
    # human run has no session at all, so it is dropped from the comparison and
    # checked on its own above.
    for i, (left, right) in enumerate(zip(scripted_lines, human_lines)):
        left = left.rsplit(",", 1)[0]
        right = right.rsplit(",", 1)[0]
        if left != right:
            fail("parity trace differs at line %d\nscripted: %s\nhuman:    %s" % (i + 1, left, right))
    rows = scripted_rows
    p1_states = {int(row["p1_state"]) for row in rows}
    if not {20, 1000}.issubset(p1_states):
        fail("parity trace did not include walk (20) and QCF_x (1000): %s" % sorted(p1_states))
    if not any(int(row["p1_cmdlo"], 16) or int(row["p1_cmdhi"], 16) for row in rows):
        fail("parity trace recorded no active command labels")
    print("ok: scripted and physical input traces match (%d rows, walk, QCF_x, command labels)" % len(rows))


def read_companion_log(path):
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]


def run_companion_case(binary, work, slot, focus_tick):
    port = free_udp_port()
    with tempfile.TemporaryDirectory(prefix="companion-p%d-" % slot, dir=str(work)) as td:
        game = Path(td) / "game"
        prepare_game(game, slot, port)
        trace = Path(td) / "trace.csv"
        clog = Path(td) / "companion.jsonl"
        companion = subprocess.Popen(
            [sys.executable, str(ROOT / "tools/external_ai.py"), "--port", str(port), "--log", str(clog)],
            cwd=str(ROOT), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        time.sleep(0.4)
        if companion.poll() is not None:
            out, _ = companion.communicate()
            fail("companion exited early: " + out)
        env = {"MUGEN_EXT_AI_TRACE": str(trace)}
        if focus_tick:
            env["MUGEN_EXT_AI_TEST_FOCUS_TICK"] = str(focus_tick)
        args = ["-nosound", "-p1", "kfm", "-p2", "kfm", "-s", "kfm",
                "-p1.life", "100", "-p2.life", "100",
                "-rounds", "2", "-sessionseed", "424242", "-p1.ai", "0", "-p2.ai", "0"]
        try:
            log, _ = run_engine(binary, game, args, env, 55, "companion-p%d" % slot)
        finally:
            companion.terminate()
            try:
                cout, _ = companion.communicate(timeout=2)
            except subprocess.TimeoutExpired:
                companion.kill()
                cout, _ = companion.communicate()
        if "ExternalAI: P%d external control active" % slot not in log:
            fail("companion run did not enable slot %d:\n%s" % (slot, log[-3000:]))
        if "ExternalAI: P%d companion responsive" % slot not in log:
            fail("companion never became responsive:\n%s" % log[-3000:])
        if log.count("Resetting round") < 2:
            fail("expected a between-round reset, log has %d:\n%s" % (log.count("Resetting round"), log[-3000:]))
        ext_lines = [line for line in log.splitlines() if line.startswith("ExternalAI:")]
        if len(ext_lines) > 6:
            fail("external AI logged %d transition lines, expected concise status:\n%s" %
                 (len(ext_lines), "\n".join(ext_lines)))
        rows = read_trace(trace)
        if not rows:
            fail("empty trace for companion p%d" % slot)
        own = "p%d" % slot
        other = "p2" if slot == 1 else "p1"
        own_states = {int(row[own + "_state"]) for row in rows}
        if not {20, 200}.issubset(own_states):
            fail("P%d bot did not walk and attack through .cmd: %s" % (slot, sorted(own_states)))
        if min(int(row[other + "_life"]) for row in rows) != 0:
            fail("P%d bot never KOed the idle opponent" % slot)
        rounds = {int(row["round"]) for row in rows}
        if not {1, 2}.issubset(rounds):
            fail("expected two rounds, saw round numbers %s" % sorted(rounds))
        round2_states = {int(row[own + "_state"]) for row in rows
                         if int(row["round"]) == 2 and int(row["rs"]) == 2}
        if 200 not in round2_states:
            fail("P%d bot did not attack again in round 2: %s" % (slot, sorted(round2_states)))
        # Round cleanup: once the fight phase ends, the bot holds nothing.
        over_rows = [row for row in rows if int(row["rs"]) in (3, 4)]
        if not over_rows or any(int(row[own + "_keys"]) != 0 for row in over_rows):
            fail("P%d bot input was not neutral during round over" % slot)
        events = read_companion_log(clog)
        sessions = [e for e in events if e.get("event") == "session"]
        tactics = {e.get("tactic") for e in events if e.get("event") == "tactic"}
        actions = [e for e in events if e.get("event") == "action"]
        if len(sessions) < 2:
            fail("companion did not observe the round-reset epoch change: %d sessions" % len(sessions))
        if not {"approach", "attack"}.issubset(tactics):
            fail("companion tactics missing approach/attack: %s" % sorted(tactics))
        approach_bit = 8 if slot == 1 else 4
        if not any(int(a["mask"]) & approach_bit for a in actions) or not any(int(a["mask"]) & 128 for a in actions):
            fail("companion actions lack approach/attack masks")
        if focus_tick:
            # Focus loss/regain must rotate the epoch and the bot must recover.
            # Checked on the trace, not on the companion's session count: a
            # round boundary landing near the focus tick would merge the two
            # rotations into one session there.
            round1_epochs = {int(row["epoch"]) for row in rows
                             if int(row["round"]) == 1 and int(row["epoch"]) != 0}
            if len(round1_epochs) < 2:
                fail("focus loss/regain did not rotate the epoch in round 1 (epochs %s)"
                     % sorted(round1_epochs))
            recovered = [row for row in rows
                         if int(row["round"]) == 1 and int(row["rs"]) == 2
                         and int(row["epoch"]) == max(round1_epochs)]
            if not recovered or not any(int(row[own + "_keys"]) for row in recovered):
                fail("P%d bot did not resume input after the focus loss" % slot)
        print("ok: scripted companion controls P%d for two rounds, KOs and cleans up (sessions=%d%s)" %
              (slot, len(sessions), ", focus recovery" if focus_tick else ""))


def run_missing_companion(binary, work):
    port = free_udp_port()
    with tempfile.TemporaryDirectory(prefix="missing-companion-", dir=str(work)) as td:
        game = Path(td) / "game"
        prepare_game(game, 1, port)
        trace = Path(td) / "trace.csv"
        env = {"MUGEN_EXT_AI_TRACE": str(trace), "MUGEN_EXT_AI_TEST_TICKS": "150"}
        args = ["-nosound", "-p1", "kfm", "-p2", "kfm", "-s", "kfm",
                "-p1.life", "100", "-p2.life", "100",
                "-rounds", "1", "-sessionseed", "424242", "-p1.ai", "0", "-p2.ai", "0"]
        log, _ = run_engine(binary, game, args, env, 20, "missing-companion")
        if "ExternalAI: P1 external control active" not in log:
            fail("missing-companion run did not enable P1")
        if "companion responsive" in log:
            fail("missing companion unexpectedly reported responsive")
        ext_lines = [line for line in log.splitlines() if line.startswith("ExternalAI:")]
        if len(ext_lines) > 4:
            fail("missing companion produced per-tick logging:\n" + "\n".join(ext_lines))
        rows = read_trace(trace)
        if not rows:
            fail("missing-companion trace empty")
        own_states = {int(row["p1_state"]) for row in rows}
        if own_states & {20, 200}:
            fail("missing companion should leave P1 neutral, saw states %s" % sorted(own_states))
        if any(int(row["p1_keys"]) != 0 for row in rows):
            fail("missing companion left a key held")
        if min(int(row["p2_life"]) for row in rows) != 100:
            fail("missing companion damaged P2")
        print("ok: missing companion leaves the owned slot neutral without per-tick logs")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    binary = args.binary.resolve()
    out = args.out.resolve()
    if not binary.exists():
        parser.error("binary not found: %s" % binary)
    if not out.is_relative_to(ROOT / "build"):
        parser.error("--out must be inside repository/build")
    out.mkdir(parents=True, exist_ok=True)
    run_parity(binary, out)
    run_companion_case(binary, out, 1, 90)
    run_companion_case(binary, out, 2, 90)
    run_missing_companion(binary, out)
    print("ok: external AI runtime qualification complete")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        sys.stderr.write("FAIL: %s\n" % exc)
        sys.exit(1)
