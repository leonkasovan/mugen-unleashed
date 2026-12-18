# External AI controller

Port addition. An optional local program can drive one fighter in an offline
1v1 Quick VS match through the same button and `.cmd` path as a human, over
loopback UDP. The stock CPU, character AI and training dummy are untouched and
stay available; this is an additional input source, not a replacement.

```sh
make -j8 MUGEN_EXTERNAL_AI=1            # Win32, Win64, Linux x64 only
```

`MUGEN_EXTERNAL_AI` defaults to `0`; `1` is the only other accepted value and
adds `-lws2_32` on Windows. Other targets (Android, Vita, linux-arm64) do not
build the module at all. Use a separate `BUILD=` or the config stamp keeps the
two modes' objects apart.

## Configuration

`[ExternalAI]` in the game tree's `data/mugen.cfg` (comments on every key are in
`res/configs/mugen.cfg`):

```ini
[ExternalAI]
Player = 0                    ; 0 = off, 1 = control P1, 2 = control P2
Endpoint = 127.0.0.1:8765     ; loopback IPv4 only; never a cloud URL
```

Parsed once at startup (`Config_Load`). `0`, or a missing group, means stock
behaviour: no socket, no log, no per-tick work. Both slots work, one bot per
match. The selected slot must be human-configured (`-p<n>.ai 0`) in an offline
Quick VS match with two root fighters; training, demo, team, arcade, speed test
and rollback are rejected with one log line and the match runs unchanged. A
build without the flag reports the feature as unavailable once. Platform
overlays never force this group.

## Running

```sh
# terminal 1, in the repository root
python tools/external_ai.py             # scripted policy, listens on 8765
```
```sh
# terminal 2, in the game directory with Player = 1
./mugen-win32.exe -nosound -rounds 1 -p1 kfm -p2 kfm -s kfm -p1.ai 0 -p2.ai 1
```

`mugen.log` shows the slot it claimed and whether the companion answered;
anything else (no companion, an expired reply, a closed socket) leaves that
fighter neutral and is reported once, not per packet. Escape, the console and
the other slot's controls keep working.

To try the optional model policy, export `DEEPSEEK_API_KEY` and
`DEEPSEEK_MODEL` and run `--policy deepseek`. The model only picks one tactic
(`approach`, `guard`, `attack`, `retreat`, `idle`) at most once every two
seconds; the companion still times every button locally and falls back to the
scripted policy on timeout, error or unknown output. The engine never contacts
a provider.

## Protocol v1

66-byte observation from the engine, 26-byte action back. `!4sBBHQQ...`, magic
`MEAI`, version 1, type 1/2, network byte order, epoch and tick echoed by the
reply, mask bits 0..9 = Up, Down, Left, Right, A, B, C, X, Y, Z. A reply is
usable for at most 12 fight ticks and 250 ms from the observation's send time;
unknown, malformed, stale, duplicate or future replies are dropped before they
can touch input. The companion validates and re-checks the same rules
(`tools/test_external_ai.py` pins both sides). Full details: `PLAN.md` §5.

## Checks

```sh
sh tools/test_external_ai.sh              # codec, config, lifecycle, UDP peer, companion units
sh tools/test_external_ai_runtime.sh      # runtime gate; requires stock game assets in install/
MUGEN_TEST_TARGET=win64 sh tools/test_external_ai_runtime.sh
```

The runtime gate builds a test binary with `--wrap=Round_Tick` and compares a
scripted producer's trace against the same timeline injected as physical keys:
it checks identical recorded commands and states, including walk and KFM's
`QCF_x` special. It then runs a real companion match on both slots (walk,
attack, KO, round reset, focus recovery) and a missing-companion match. The
scratch fixtures disable background character precaching, which is not part
of this test. CI runs the asset-free gate on all three desktop targets.

Both gates passed on Win32, Win64 and Linux x64 (Ubuntu under WSL), using a
KFM mirror match with `-sessionseed 424242`. On Windows, `Player = 0` was
also log-identical to the feature-off binary (`tools/compare_logs.py`, Quick
VS and AI-vs-AI). One Windows capture measured p95 logic of 0.59 ms with no
companion, 0.62 ms with one, and 0.91 ms with the physical-key timeline;
these runs don't isolate a causal timing difference. Android and Vita builds
and a live DeepSeek call were not tested; the fake-provider tests cover
adapter timeout, backoff, stale and malformed replies.
