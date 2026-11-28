# CNS scripting

CNS is M.U.G.E.N's character state language. Use it to control movement, attacks, animation, effects and transitions. This guide describes the M.U.G.E.N 1.1-style behavior in mugen-unleashed. For structured scripts with local variables and functions, see [ZSS scripting](ZSS_SCRIPTING.md). CNS remains the right choice if your character must also run in the original Elecbyte engine.

## Character files

Work on a copy of a playable character until the new states work. A state file alone is not a character: the DEF selects the files, the AIR supplies animations and collision boxes, the SFF supplies sprites, and the SND supplies sounds.

```ini
; In chars/example/example.def. Keep the rest of the character's DEF.
[Files]
cmd = example.cmd
cns = example.cns
st = example.cns
st0 = moves.cns
stcommon = common1.cns
sprite = example.sff
anim = example.air
sound = example.snd
```

| Key | Purpose |
|---|---|
| `cns` | Constants file, containing sections such as `[Data]`, `[Size]`, `[Velocity]`, and `[Movement]`. `Const(...)` reads character constants. |
| `st` | Primary state file. It may be the same file as `cns`, or a separate file. Set it explicitly. |
| `st0` … `st9` | Optional additional state files, loaded in numeric order. Split files by move or subsystem, but give each move a unique state number. |
| `cmd` | Input definitions and, traditionally, the `[Statedef -1]` command dispatch. The loader reads its state sections after `st` and `st0` … `st9`. Keep a state section in an all-CNS character's CMD. |
| `stcommon` | Common states, loaded last when specified. For a normal character keep its working common-state file: it supplies standard states for actions such as movement, landing, guarding and recovery. |

The filename extension does not determine whether an ordinary CNS file contains constants, states or both; the DEF entry does. A file ending in `.zss` in a state slot is an explicit exception; the [ZSS guide](ZSS_SCRIPTING.md#add-zss-to-a-character) explains that routing. Keep the character's original `[Info] mugenversion` while you work unless you deliberately want to change compatibility behavior; some controllers and triggers are version-gated.

Use exact filename casing in the DEF. INI-style keys and controller names are generally case-insensitive, but paths must resolve on the host filesystem. Comments start with `;`. Use plain text, a `[Statedef number]` header followed by entry properties, then `[State number, label]` controller sections. The label is for you; it is not a branch target. Keep controllers immediately below the state they belong to, and do not use a repeated state number as a way to combine two moves.

## State entry and execution

A nonnegative state number identifies behavior, not an animation. They can share a number by convention, but `[Statedef 210]` and `anim = 210` select different things. State `0` is conventionally standing idle. Entry properties apply when the state is entered; controller sections are evaluated in file order when the state runs. `Time` starts at `0` on entry. A successful `ChangeState` ends the old state's controller pass and the new state can execute in the same game tick. Never make two states unconditionally change to one another.

| Entry property | Meaning |
|---|---|
| `type` | `S` standing, `C` crouching, `A` airborne, `L` lying, `U` unchanged. Default `S`. |
| `movetype` | `I` idle, `A` attack, `H` being hit, `U` unchanged. Default `I`. |
| `physics` | `S` standing, `C` crouching, `A` airborne, `N` none, `U` unchanged. Default `N`. Pick deliberately: stock airborne physics and manually scripted velocity do not behave the same. |
| `anim`, `ctrl` | Select the entry animation and whether the player has normal control. Omit to leave unchanged. For an attack, usually set `ctrl = 0`, then restore it on exit. |
| `velset` | Initial `x, y` velocity. Omit to preserve velocity. Positive X is forward relative to facing; negative Y is upward. |
| `sprpriority`, `facep2`, `poweradd` | Draw priority, face the opponent at entry, and power added at entry. |
| `juggle` | Air-juggle cost for the move. |
| `hitdefpersist`, `hitcountpersist`, `movehitpersist` | Normally zero: the corresponding hit data is cleared on transition. Enable only when a move deliberately carries it into another state. |

Negative states are scheduled, not entered like a numbered move. Their bodies read `Time`, `StateNo`, etc. from the player's current state. `-1` is normally command dispatch; `-2` is for background character logic; `-3` is for own-state background logic that should not run while another character owns the current state. Eligible players process `-3`, then `-2`, then `-1`, then the current state. Helper and key-control rules affect which passes run. Do not put entry properties or `persistent` counters in negative states; use explicit guards, time tests or variables instead. `-4` is not a vanilla CNS state pass.

### Controllers and triggers

Every controller has a `type` and a trigger group starting at `trigger1`. Additional fields depend on the controller. `triggerall` applies to every numbered group; repeated lines **in the same group are ANDed**, and **different groups are ORed**. Number groups consecutively. Use `trigger1 = 1` only when you really want it checked every state tick.

```ini
[State 210, exit at end or after a safety timeout]
type = ChangeState
triggerall = RoundState = 2
trigger1 = AnimTime = 0
trigger2 = Time >= 60
value = 0
ctrl = 1
```

| Controller option | Behavior |
|---|---|
| `persistent = 1` (default) | May execute each eligible tick when the triggers pass. |
| `persistent = 0` | Execute once per entry into an ordinary state, **when the conditions first become true**. Unlike `Time = 0`, it can fire late. |
| `persistent = N` | In an ordinary state, wait between successful executions. Use a small positive integer; the underlying counter is byte-sized. This is not a substitute for an exact tick condition. |
| `ignorehitpause = 1` | Allow evaluation during hitpause; does not bypass triggers or make the player immune to `Pause` or `SuperPause`. Off by default. |

Put reads before controllers that change what they read. For example, put a one-shot sound or an effect above the `ChangeState` which would otherwise exit the move first.

## Expressions and triggers by task

- `=` compares (`StateNo = 210`); `:=` assigns in supported variable expressions (`var(10) := 1`). Prefer `VarSet` or `VarAdd` for state changes so trigger tests stay free of side effects. `!=`, `<`, `<=`, `>` and `>=` compare numbers. `&&`, `||`, `^^`, `!` are logical operators. Do **not** depend on CNS `&&` or `||` to skip evaluating the right operand; use separate trigger lines for guards or `Cond(test, yes, no)` when only the selected branch should run. `IfElse` is not a lazy guard.
- `+`, `-`, `*`, `/`, `%` and `**` do arithmetic. Use `2.0` rather than `2` when you intend floating-point division. `&`, `|`, `^` and `~` are integer bitwise operators; parentheses help avoid legacy parser quirks. `Time = [3, 7]` includes both endpoints; use `(` or `)` on the side to exclude. This is an interval, not a list of two values.
- An unavailable redirected player or invalid evaluation can produce **bottom** (an undefined expression value, not necessarily numeric zero). A directly undefined trigger does not pass. Do not depend on invalid reads as logic or assume all operators propagate them identically.
- Redirection changes the subject of a trigger, not the subject of a controller: `enemynear, StateType = A` reads the nearby enemy. `parent, ...` is useful to a helper, `root, ...` reads its root, `helper(id), ...` reads an existing helper, and `target(id), ...` reads a captured target. Test that the entity exists on its own trigger line first; for example, `trigger1 = NumTarget(17) > 0` followed by `trigger1 = (target(17), Life) > 0`. Commas also separate controller arguments, so parenthesize a redirected expression if it is one item of a list.

| Need | Common triggers |
|---|---|
| State and control | `StateNo`, `PrevStateNo`, `Time`, `Ctrl`, `StateType = S`, `MoveType = A` |
| Animation timing | `Anim`, `AnimTime`, `AnimElem = 3`, `AnimElemTime(3)`, `AnimExist(210)` |
| Movement and spacing | `Pos X`, `Pos Y`, `Vel X`, `Vel Y`, `Facing`, `P2BodyDist X`, `FrontEdgeBodyDist` |
| Input, AI and round | `Command = "name"`, `AILevel`, `RoundState`, `RoundNo`, `GameTime` |
| Combat result | `MoveContact`, `MoveHit`, `MoveGuarded`, `HitPauseTime`, `GetHitVar(damage)`, `Life`, `Power` |
| Entities and values | `IsHelper`, `NumHelper(id)`, `NumExplod(id)`, `NumTarget(id)`, `var(n)`, `fvar(n)`, `Const(data.life)`, `Random` (0–999) |

`AnimTime = 0` is suitable for leaving a finite, non-looping action; it is not a generic loop terminator. `AnimElem = N` tests the start of that animation element. If you need a window around it, use `AnimElemTime(N)` with an explicit range. `StateType` and `MoveType` compare against literal letters, not numbers. Reserve your own variable slots: `var(0)` … `var(59)` are integer slots, `fvar(0)` … `fvar(39)` are float slots. They are per player entity (helpers have their own bank); `sysvar` and `sysfvar` are engine-reserved. Re-entering a move does not clear `var`/`fvar`; check `[Data] IntPersistIndex` and `FloatPersistIndex` for round reset behavior. Document slots in the character's files so different moves do not overwrite each other's flags.

## A complete move: command, animation, hit and exit

This example uses state and animation `210`; choose a free number in your character and create a finite AIR action with attack collision (`Clsn1`) on element 2. Keep the character's normal hurt boxes (`Clsn2`), too. Don't put it into a character that already defines the same number without renumbering both references.

Add the command before the first `[Statedef]` in the CMD. Append the controller under the existing `[Statedef -1]`; do not create a second copy of that section.

```ini
[Command]
name = "example_strike"
command = x
time = 1
```

```ini
[State -1, example strike]
type = ChangeState
triggerall = RoundState = 2
triggerall = Command = "example_strike"
triggerall = StateType = S
trigger1 = Ctrl
value = 210
```

Add the move to a loaded state file:

```ini
[Statedef 210]
type = S
movetype = A
physics = S
anim = 210
ctrl = 0
velset = 0, 0

[State 210, arm the hit at the active element]
type = HitDef
trigger1 = AnimElem = 2
attr = S, NA
damage = 35, 0
hitflag = MAF
guardflag = MA
pausetime = 8, 8
ground.type = High
ground.slidetime = 10
ground.hittime = 12
ground.velocity = -3, 0
air.velocity = -2, -3

[State 210, return control]
type = ChangeState
trigger1 = AnimTime = 0
value = 0
ctrl = 1
```

`attr = S, NA` is a standing normal attack. `damage` gives normal and guard damage; `pausetime` gives attacker and defender hit pause. `hitflag` selects targets the attack can hit; `guardflag` selects the allowed guard levels. `HitDef` configures the hit, not an instant damage command: the engine still needs an overlap of the attack box with the opponent's hurt box, a legal target, and the appropriate hit/guard and juggle conditions. Repeatedly arming a hit with `trigger1 = 1` can cause unintended extra hits. `HitDef` values depend on the intended move; the example is a starting point, not a balanced attack specification.

In the CMD, uppercase `F`, `B`, `U`, `D` and combinations like `DF` are directions (`F`/`B` are facing-relative); lowercase `a`, `b`, `c`, `x`, `y`, `z`, `s` are buttons. Commas sequence inputs, `+` combines simultaneous inputs, `/` means held, `~` means released (optionally after a hold duration), `$` allows direction components (e.g. `$D` matches down or a down diagonal), and `>` constrains intervening inputs. `time` is the command recognition window; `buffer.time` keeps a matched command available briefly. Match the quoted name in the controller exactly. Put a longer motion before a competing simple command when appropriate, and order `ChangeState` controllers so the action you want has priority.

### Choose the right controller

| Task | Typical controllers and important inputs |
|---|---|
| Move and stop | `VelSet`, `VelAdd`, `VelMul`, `PosSet`, `PosAdd` (`x`, `y`); `CtrlSet` (`value`); `StateTypeSet` (`statetype`, `movetype`, `physics`). |
| Change behavior or visuals | `ChangeState` (`value`, optional `ctrl`, `anim`); `SelfState` to return to the player's own state table from an opponent-owned state; `ChangeAnim` (`value`, optional `elem`). `ChangeAnim2` uses the animation source of the custom state owner, not an ordinary animation swap. |
| Attack, protection, throws | `HitDef`; `HitBy`/`NotHitBy` (`value`, `value2`, `time`); `HitOverride`; `ReversalDef`; `TargetBind`, `TargetState`, `TargetLifeAdd`. Guard target operations with a valid target and give the victim in a custom state a way back via `SelfState`. |
| Child entities | `Helper` for a separate state machine; `Explod` for an animation effect; `Projectile` for a moving hit entity; `DestroySelf` for helpers, `RemoveExplod` for visuals. Give spawned entities explicit lifetime/cleanup rules. |
| Variables and effects | `VarSet` / `VarAdd` with `v` or `fv` and `value`; `PlaySnd` with a `group, index` from the SND; `PalFX`, `EnvShake`, `Pause`, `SuperPause`; `AssertSpecial` for flags that often need reasserting while active. |
| Diagnostics | `DisplayToClipboard` replaces the debug text, `AppendToClipboard` appends; give a `text` format and matching `params`. `Null` performs no action. |

These are common patterns, not an exhaustive parameter list. For the engine's parser and version checks see [`src/sctrl.c`](../src/sctrl.c); for trigger spelling and evaluation see [`src/trigger.c`](../src/trigger.c). The constants loader is in [`src/char.c`](../src/char.c). Begin by adapting a known working controller rather than guessing at parameter names or copying Ikemen-only options into CNS.

## Test and troubleshoot

From the game directory run a small match with the modified character, e.g. on Windows:

```bat
mugen-win32.exe -p1 example -p2 kfm
```

On Linux use the corresponding installed binary; see [Building](BUILDING.md). Use `-nosound` only when sound behavior is not part of the test. Toggle debug mode with Ctrl+D when `[Debug] AllowDebugMode` is enabled (or start with `[Debug] Debug = 1`). Check the effective config and inspect `mugen.log` for load errors and recent state/trigger diagnostics. For a temporary overlay:

```ini
[State -2, trace]
type = DisplayToClipboard
trigger1 = 1
text = "state=%d time=%d anim=%d"
params = StateNo, Time, Anim
```

Add the trace under the existing `-2` state (or define `-2` if none is present); remove it before distribution.

| Symptom | First check |
|---|---|
| Character does not load | The DEF file paths and case; the first reported CNS error; missing `type`/`trigger1`; character version requirements; correct `st` and `cmd` fields. |
| Move never starts | Command name, actual command buffer, `Ctrl`, state type, competing earlier transitions, and the controller's trigger groups. |
| Animation plays but nothing hits | `Clsn1`/`Clsn2`, the active element, `attr`/flags, and whether `HitDef` fires for that tick. |
| Fighter is stuck or skips effects | A looping or missing exit animation, missing `ctrl = 1` on return, an early state change, or a same-tick `ChangeState` cycle. |
| Effect repeats or never runs in hitpause | One-shot versus repeated trigger, `persistent`, and `ignorehitpause`. Test a real hit; an idle-state test does not exercise hitpause. |

Test both facings, hit and block, a whiff, a round reset, and interruption by an opponent. For throw/custom states test with another character instead of only a mirror match. For engine contributors, [`tools/test_cns_abi.sh`](../tools/test_cns_abi.sh) exercises engine parsing and execution boundaries on the host; it does not replace testing the character in the game.
