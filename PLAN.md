# External AI controller for MUGEN

**Status:** Engine input and UDP transport, scripted companion, and optional DeepSeek adapter are implemented. See [External AI](docs/EXTERNAL_AI.md) for current usage, desktop qualification, and remaining test gaps. The sections below record the original implementation plan.

## 1. Goal and scope

Let a local program control P1 or P2 in an offline 1v1 Quick VS match through the same button and command path as a human. Ship a deterministic scripted companion first. Then add an optional DeepSeek policy that chooses tactics; the companion, not the model, times the buttons. An API outage, delayed reply, or missing companion must never stall the match or leave a button stuck.

- **First supported builds:** Win32 (fidelity reference), Win64, and native Linux x64 via the root Makefile. Both sides are selectable, but only one side is bot-controlled per match. The other side can be a human or the existing CPU.
- **In scope:** structured fight observations, virtual fighter controls, a documented local protocol, a Python reference companion, and an optional DeepSeek adapter. First gameplay target: a Kung Fu Man mirror match on a stock 2D stage.
- **Out of scope:** netplay and rollback/resimulation, team/turns matches, training/demo/arcade, menu automation, Android/Vita/ARM64 enablement, cloud access from the engine, model training, and automatic combo discovery. No engine-side provider SDK, plugin framework, character changes, or GUI.
- **Fidelity:** the existing CPU, training dummy, character AI, input timings, and original layout/address annotations stay intact. This is an explicitly opt-in `Port addition`, not a replacement for the reconstructed AI.

## 2. Current behavior and extension point

| Source | Why it matters |
|---|---|
| [`src/ai.c`](src/ai.c#L362) | `Ai_Tick()` is the internal CPU path: it handles queued presses, the training dummy, and `Ai_Think()`. `Ai_UpdatePlayer()` can also activate command labels directly. Neither path needs to change. The `ElecbyteAIB` files are learned move data, not a model interface. |
| [`src/round.c`](src/round.c#L785) | `Round_Tick()` sets input facing, routes physical events to human players, runs CPU/round-state logic, then processes player inputs. This is where a second **human input producer** belongs. |
| [`src/char.c`](src/char.c#L144), [`src/playerinput.c`](src/playerinput.c#L52), [`src/cmdinput.c`](src/cmdinput.c#L98) | Commands consume the existing ring and held-key state. `Player_UpdateInput()` takes at most one ring event per tick; the command parser distinguishes normal from engine-generated edges. Order and timing matter. |
| [`src/matchload.c`](src/matchload.c#L1558), [`src/trigger.c`](src/trigger.c#L2015) | Quick VS `-p<n>.ai` overrides set CPU ownership. Keep the bot side at `p->ai == 0`, so `AILevel` is still zero and character CPU-only branches do not fight the bot. |
| [`src/config.c`](src/config.c#L255), [`res/configs/mugen.cfg`](res/configs/mugen.cfg) | `Config_Load()` reads the active `data/mugen.cfg` and platform overlay. The file under `res/` is the embedded default for fresh installs, not a live setting for existing installs. Unknown keys currently do nothing. |

**Prototype with the existing build:** from a compatible game directory, start `mugen-win32.exe -p1 kfm -p2 kfm -s kfm -p1.ai 0 -p2.ai 1`. Keep `[Input] P1.UseKeyboard = 1` and use the configured `[P1 Keys]`. [`tools/win_input.py`](tools/win_input.py) can demonstrate directional key events on Windows with the game foregrounded. It is not a frame-synchronous bot or a game-state feed. This smoke test verifies the control path without any model or native changes.

## 3. User configuration and build

Add one optional group to `res/configs/mugen.cfg` when the native feature lands:

```ini
[ExternalAI]
; 0 = disabled (default); 1 = control P1; 2 = control P2.
; One human-configured slot in offline 1v1 Quick VS only.
Player = 0

; Loopback UDP destination for the local companion. Default shown.
; Numeric IPv4 loopback only; port 1..65535. This is NOT a cloud API URL.
Endpoint = 127.0.0.1:8765
```

- Parse at startup in `Config_Load()`, not in `Options_Load()` or `Options_Save()`. Missing group or `Player` means off; missing `Endpoint` uses the default. Accept only integers `0`, `1`, `2` and the literal host `127.0.0.1` with a valid decimal port. No clamping, hostnames, wildcard addresses, URL schemes, or trailing junk. A malformed enabled configuration logs a single actionable warning, stays off, and leaves original controls available. An endpoint is irrelevant when off.
- Keep `[ExternalAI]` in the base configuration, not forced by platform overlays (`src/configmerge.c`). Do not rewrite the player's settings or change extraction behavior. A user with an existing install adds the group to their `data/mugen.cfg` explicitly.
- Add an initial `MUGEN_EXTERNAL_AI=1` Makefile opt-in, default `0`, and include it in `CONFIG_ID`. Enable only the supported targets, link `-lws2_32` only for enabled Windows builds, and keep socket headers in the new module. Guard shared call sites and builds so Android, Vita, and default desktop builds need no socket code or new dependencies. Use direct `make` initially; no new build-script setup/download flags.
- Store settings and the match session in a small new module (proposed `src/external_ai.c` and `.h`), outside `Player`/`GameVars` layout. A feature-off build does not open sockets or log during ordinary gameplay. If a user selects a nonzero `Player` on an unsupported build, report that the feature is unavailable once and leave normal control alone.
- Select the side using `Player`, not a new `-p<n>.ai` value and not `[Options] Difficulty`. If the selected slot is CPU-controlled, report the conflict and leave the match unchanged. Model ID and API key belong to the companion's environment, never to a distributable game config.

## 4. Architecture and match lifecycle

```text
MUGEN observation -> local UDP companion -> current desired button mask
                              ^                         |
                   optional DeepSeek tactic             v
                         normal .cmd/CNS <- MUGEN virtual human input
```

The earlier HTTP endpoint sketch becomes **loopback UDP for v1**. Observations and actions are small and supersede old ones. Nonblocking datagrams plus an expiry rule avoid an engine-side HTTP client, request worker, reconnect queue, and in-frame waits. The companion still uses HTTPS for DeepSeek. No cloud call is made on the game thread.

### Match ownership

1. At match entry, check the opt-in config, Quick VS, two root fighters (one per side), human ownership of the selected slot, and no rollback request or demo/training/test-speed mode. Confirm against the loaded match and the final AI overrides, not just the command-line request. A match that fails this gate is stock behavior. Open/close the transport at match boundaries; [`Match_Run()`](src/gameflow.c#L548) owns the screen lifetime. Claim only a valid selected root and the helpers with `keyctrl` that inherit its bindings, not the entire team or unrelated helpers.
2. Keep ownership until match exit. Suppress physical **fighter** input only for owned recipients in `Round_Tick()`; do not suppress system keys, Escape, console handling, or the opponent's controls. During intro, pause, or between rounds, the bot supplies no actions. Once a match has been enabled, a socket failure or missing companion leaves that side neutral and reports why; it does not silently switch to CPU or mix in keyboard events.
3. Check the active fight phase after `Round_RunState()` (`round_state == 2`) and apply accepted input before autoturn and `Player_UpdateInput()`, using the same facing conversion/order as the physical path. Use the normal root/opponent selection and handle null, inactive, or replaced actors. Publish observations only for active fighting ticks when bot input is permitted. Respect global input block/disable, defocus, and input locks. Do not conflate `ctrl == 0` or ordinary hitpause with a disconnected controller: stock combat command buffering still matters.
4. Invalidate the current input epoch on round/phase exit, round reset, focus loss, console or other input blocking/pause, fast-forward, or controlled-player replacement. Clear the owned slot's held buttons and stale **bot-owned** ring/command input at hard invalidation, without emitting a fake release that could trigger a charge move; leave other players, combat state and the engine's facing/lock state intact. Discard outstanding decisions. Observe focus loss at the event callback (`System_OnFocusLost()`), so a loss and regain in the same poll cannot slip through. Check early-return and paused-screen paths; cleanup must happen by the next eligible input tick even if no round tick ran during the pause.
5. Keep physical `Input_Resync()` from reintroducing keys on the owned slot and its key-control helpers when input unblocks or a round resets. The relevant paths are in `Player_UpdateInput()` and `Round_Reset()`; audit all callers for the owned recipient. A new fighting epoch starts neutral and requires a new observation/reply. Close the socket and clear ownership on match end, early exit/error, or normal shutdown. Cleanup must be idempotent.

### Button application

- Use absolute screen-space `Up`, `Down`, `Left`, `Right`, `A`, `B`, `C`, `X`, `Y`, `Z` only. Translate to `KEY_*` and apply the recipient's current `Input_SetFlipped()` mapping exactly once. Route a normal press or release through `PlayerInput_Push()`; do not set `cmd_active`, change character states, or tag ordinary bot events as synthetic (`0x20`). Do not move CPU or rollback code into the new path. [`src/helper.c`](src/helper.c#L175) shows how key-control helpers inherit their parent's inputs.
- A datagram proposes a **complete held mask**, not a queued macro. Compare it to the actual world-space held state, emit **at most one ordinary changed edge per fight tick**, releases before presses in a fixed bit order, and do nothing for unchanged bits. Deliver the same ordered world-space edge to matching key-control helpers through their own facing conversion. Keep the existing ring behavior for engine-generated facing changes. This avoids bunching several direction edges into one engine tick while still recovering from a lost UDP packet. Do not replay missed transitions late.
- Report back the root's applied mask, so the companion can advance an ordered motion only when its previous step reached the engine. A full mask is not a guarantee that a `.cmd` matched: include an idle tick where needed for the command parser to flush pending buttons. Test a motion, a button chord, and a held/released direction against an equivalent ordinary input trace before claiming command parity.

## 5. Local protocol v1

One connected IPv4 UDP socket in MUGEN, with an ephemeral local port; one companion listener bound to `127.0.0.1:<port>`. The companion replies to the snapshot sender. The connected engine socket receives only from the configured address/port. Neither side binds to a LAN or wildcard address. This does **not** authenticate the user's local processes; run only a trusted companion. No exec, script strings, paths, input beyond the fighter slot, or downloaded code in the protocol.

| Fields | Encoding |
|---|---|
| Common header | `MEAI` (4 ASCII bytes), version `u8 = 1`, type `u8` (`1` observation, `2` action), total datagram length `u16`, epoch `u64`, observation tick `u64`. Header is 24 bytes. All multi-byte fields are in network byte order. |
| Observation payload | `slot u8` (`1`/`2`), `facing i8` (`-1`/`+1`), flags `u16` (bit 0: self has `ctrl`, bit 1: opponent has `ctrl`), currently applied mask `u16`, then nine `i32`: `dx`, `dy`, self life, self max life, opponent life, opponent max life, self power, self state number, opponent state number. Total 66 bytes; Python `struct` format `!4sBBHQQBbHH9i`. |
| Action payload | Desired mask `u16`, using the epoch and tick **echoed from the observation**. Total 26 bytes; Python format `!4sBBHQQH`. |
| Mask | Bits 0..9 = Up, Down, Left, Right, A, B, C, X, Y, Z. Zero is neutral. Reject unknown bits and opposing Left+Right or Up+Down. No Start/system buttons. |

- Sample before character state updates, after applying this tick's virtual edge. `dx`/`dy` are opponent position minus self in the controlled character's local coordinate scale, right/down positive, rounded toward zero and representable as signed 32-bit integers; reuse the engine's coordinate conversions. Do not use signed-facing `P2Dist X` directly for world-space `dx`. Omit a snapshot rather than serializing an invalid actor or non-finite position. No identifiers, pointers, raw structs, paths, or screen/audio data on the wire.
- The epoch identifies a continuous eligible fighting interval. Rotate on invalidation; use a per-process monotonic generation and a fresh socket per match, not the simulation RNG. Tick numbers start at zero in each epoch and advance per eligible fighting tick. The first snapshot precedes the first accepted action. The model does not supply tick IDs.
- Accept replies only for the current epoch and a successfully published tick still in a small recent window. Require a strictly newer tick than the last accepted one; of the valid replies drained this tick, use the newest. Keep send timestamps for the last 13 eligible ticks. An action is usable at most 12 ticks and less than 250 ms from the **observation's send time** (whichever expires first); duplicates or late arrivals cannot extend this. Check freshness again before applying any remaining edge. If a previously live controller expires, make the bot neutral, discard pending bot input, and require a fresh observation/reply before acting. The wall-clock rule is also checked on resuming after a long frame.
- On each eligible tick, attempt at most one send and drain at most eight datagrams; use a single snapshot and a single desired-mask state, not an ever-growing packet or input queue. No DNS, waits, retries in a tick, or thread joins. Missing packets, would-block, and loopback port-unreachable errors are expected and do not abort the match. Do not log them per tick. Bound receive size and reject malformed, oversized/truncated, wrong-version/type, conflicting, future, duplicate, and stale packets before updating control state.
- Serialize explicit fields rather than sending C structs or casting unaligned buffers. Tests should pin both sizes and byte order. Example: action for epoch `1`, tick `5`, Right+A is `4d454149 01 02 001a 0000000000000001 0000000000000005 0018` (spaces shown for readability).

## 6. Reference companion and DeepSeek

**First deliverable:** `tools/external_ai.py` using Python's standard library (`socket`, `struct`, `time`). Default is an offline scripted controller. It validates observations, remembers only the latest snapshot and one local action sequence per active engine session, and emits a full mask tagged with the snapshot used by the local controller. Reset on epoch changes, a new session, or a gap in observations. Keep the first script small: approach from outside range, tap an attack at close range, move back or guard when selected; use game ticks and applied-mask feedback for release/press timing. It must be possible to reproduce a timed sequence without a model, credentials, or internet.

**Optional `--policy deepseek`:**

1. The UDP loop remains independent of model calls. A single worker with at most one outstanding HTTPS request reads the latest numeric observation, asks for one exact tactic (`approach`, `guard`, `attack`, `retreat`, `idle`), and returns only that enum. The input executor converts it into buttons using fresh game state and bounded local sequences. It never executes model text, relays model-supplied masks, or lets the model choose a player, duration, or command label.
2. Read `DEEPSEEK_API_KEY` and `DEEPSEEK_MODEL` from the companion environment. Use the official HTTPS chat completions endpoint with certificate verification, no redirects, a small response-size cap, and a two-second initial I/O timeout. Treat this as an I/O timeout, not a guaranteed total wall-clock deadline; the UDP loop must never wait for or join the worker indefinitely. No secrets, raw provider responses, or authorization headers in logs. Don't hard-code a model ID. Keep the prompt to the fixed schema and permitted tactics; no asset file contents or user text leave the machine.
3. Request at most once per two seconds while observations are live. Keep only the latest observation; do not build a backlog or automatically retry every snapshot. Discard results from an expired/replaced session or older than three seconds from request start. Rate limit, back off on service failures (cap at ten seconds), and cap provider output. Unknown/non-enum output, timeout, missing credentials, HTTP errors, or expired tactics go back to the scripted policy with a concise diagnostic. No reply from the model is required for UDP to remain responsive.
4. Distinguish the two expiry layers: model tactics are slow and optional; the local controller still sends current, short-lived button masks. If the companion itself stops producing those masks, MUGEN neutralizes the slot. Neither layer toggles on the built-in CPU as a fallback.

The model integration is for coarse decisions, not reaction speed. At stock 60 Hz one **entire** simulation tick is about 16.7 ms. Test the bot's ability to control and recover before evaluating whether the model improves gameplay or is worth its latency and cost.

## 7. Implementation order and gates

| Milestone | Work and likely files | Required result before proceeding |
|---|---|---|
| **M0 — Baseline** | Run the existing keyboard smoke and record off-path Win32/KFM logs in a scratch game tree. Examine existing [`tools/test_zss_kfm.sh`](tools/test_zss_kfm.sh) and [`tools/test_zss_kfm_runtime.c`](tools/test_zss_kfm_runtime.c) for the deterministic `Round_Tick` test hook. | P1 ordinary input works with `-p1.ai 0`; the original CPU still works on the other slot. Baseline seed, assets, commands and timeout recorded. |
| **M1 — Virtual input first** | Implement ownership and a test-only scripted producer with no transport. Work in `round.c`, `playerinput.c`, `char.c`, `matchload.c`, and the needed match/focus boundaries in `gameflow.c`/`system.c`. | Same `.cmd` activation and relevant state trace as equivalent human input; helpers and opponent isolated; neutral/resume works. `ai.c` and character data unchanged. |
| **M2 — Local transport/config** | Implement `external_ai.c/.h`, bounded codec and socket I/O, config and Makefile gating, and a fake loopback peer test. Mark defaults and units in `res/configs/mugen.cfg`. | Connect/disconnect/restart and bad-packet tests pass on Windows and Linux; no sockets or gameplay differences in the disabled path. No model needed. |
| **M3 — Offline reference bot** | Implement the scripted Python companion and document the launch steps and protocol. | Automated offline KFM match demonstrates motion, attacks, round cleanup and both P1/P2 mappings. Manual joystick/keyboard testing confirms the other slot and system keys still work. |
| **M4 — Optional DeepSeek** | Add the one-request adapter and fake-provider tests; document opting in, data sent, timeout and cost behavior. | Live/local test only with an explicitly supplied key; fake-provider CI covers slow, failing, stale and malformed replies. The match keeps running on the local script throughout. |
| **M5 — Qualification** | Run platform builds and fidelity/performance checks; add user-facing usage to the repo docs. | Report which builds and scenarios passed, include measured tick impact, and list any untested targets. Keep the flag opt-in until the supported target gates pass. |

## 8. Verification checklist

- **Configuration and activation:** missing group, `Player=0`, invalid player/endpoint, feature not built, selected slot already on CPU, both slot selections, missing second fighter, training/team/demo, speed test, and rollback/rollbacktest. Unsupported modes do not claim an input slot or open a socket. An overlay must not turn the feature on.
- **Input parity:** neutral, walk/jump/guard, direction reversal and facing flips (including `InputDirMode=1`), button taps and releases, a motion command, a chord, a charge release, command buffering during hitpause, a key-control helper, and isolation from opponent and physical input. Verify `AILevel == 0` for the bot and that pause/Escape still work. Reuse a small deterministic runtime harness rather than judging by screenshots alone.
- **Lifecycle:** start with no companion, attach mid-round, kill and restart while holding a direction or attack, pause/unpause, focus lose/regain including same-poll events, open/close console, lock/unlock input, end a round, begin the next round, and exit mid-match. Check both held state and old command-ring events; no stale control survives and a timeout must not fire a charge-release move.
- **Protocol:** golden sample and round-trip codec tests; reject wrong size/version/type, oversize/truncated, invalid masks, opposite directions, old generation, duplicate, out-of-order, future, or unknown tick. Fake peer drops, delays and floods packets with no unbounded work or logs. Pin the expiry behavior on both tick age and monotonic elapsed time.
- **Provider:** inject fake HTTP responses below the adapter's response parser for unknown tokens, invalid JSON, timeout, 429, 5xx and replies after epoch change. Check the one-request bound, backoff, neutral input on local transport expiry, and no API call with `--policy scripted`. Live DeepSeek is a manual smoke test, not a CI dependency or proof of bot strength.
- **Fidelity and performance:** compare feature not built vs built with `Player=0`, using the same seed, assets and time bounds in win32 baseline runs and [`tools/compare_logs.py`](tools/compare_logs.py). Run existing input/rollback regression tests where supported; any change to an original path must be explained. For active play compare scripted companion, missing companion, and feature-off captures using `MUGEN_FRAME_TRACE`; report median/p95/p99 logic time and any missed ticks. Bound work by construction; aim for less than 0.25 ms p95 added game-thread work on the desktop reference, and investigate misses rather than hiding them in mean FPS.
- **Build and hygiene:** use [`docs/BUILDING.md`](docs/BUILDING.md) for MinGW/Linux toolchains and platform checks. Verify Win32, Win64 and Linux x64 with and without the feature; verify Android/Vita shared-source compile guards and report unavailable SDK/device checks. Use a separate `BUILD=` or the config stamp for feature-on/off builds. Copy only needed fixtures into `build/tmp/external-ai/`; put logs, downloaded test data, and scratch files inside the repo and remove what was created. Do not alter `install/` for the tests.

## 9. Intended launch flow once implemented

1. Build with `make MUGEN_EXTERNAL_AI=1` in a supported toolchain. Use the appropriate binary from `build/` in a compatible game directory, and add the optional group to that directory's `data/mugen.cfg` with `Player = 1`.
2. Start `python tools/external_ai.py` from the repo root (default loopback port `8765`, matching `Endpoint`). Start a stock Quick VS match from the game directory with `-p1 kfm -p2 kfm -s kfm -p1.ai 0 -p2.ai 1 -rounds 1`. To use P2, swap the AI flags and set `Player = 2`.
3. Confirm the log shows selected slot, companion responsive, and clean match end. Connection/status and recovery messages should be on transitions, not per packet. For scripted debugging, test disconnection before enabling the model. To try DeepSeek, export `DEEPSEEK_API_KEY` and `DEEPSEEK_MODEL` and run the companion with `--policy deepseek` instead.
4. To stop the bot, end the match and set `Player = 0` before the next launch. No game assets need changing, and no credentials or provider SDK go in the engine.
