# ZSS scripting

ZSS (Zantei State Script) is a structured character state language from Ikemen GO. This engine implements a **numeric, 2D subset**: it runs ZSS state bodies using M.U.G.E.N's normal player state machine, expressions and combat controllers. It is not a general Ikemen GO compatibility layer. Use [CNS](CNS_SCRIPTING.md) if the same character must run in the original Elecbyte engine. Read that guide for state types, animation, command inputs, collision boxes and combat semantics shared by both languages.

## Add ZSS to a character

Start with a playable character. Keep its constants (`cns`), input definitions (`cmd`), AIR, SFF and SND. In `[Files]`, put `.zss` paths in `st`, `st0` through `st9`, or `stcommon`; there is no automatic search for a replacement `.zss` next to a CNS file. A name ending in `.cns.zss` is still a ZSS path.

```ini
; Example: only the new moves use ZSS. Keep the other working DEF entries.
[Files]
cmd = example.cmd
cns = example.cns
st = example.cns
st0 = moves.zss
stcommon = common1.cns
sprite = example.sff
anim = example.air
sound = example.snd
```

For a full port, use `st = main.zss`, list additional scripts in `st0` … `st9`, and use a compatible `stcommon` (CNS or `.zss`). `cmd` still names an INI-style `.cmd` file, not a ZSS script. If ZSS was loaded via `st` or `st0` … `st9`, the CMD can contain just input declarations and defaults/remapping; put `[StateDef -1]` in a loaded ZSS file if moving command dispatch there. A ZSS common file alone is loaded too late to relax the CMD state requirement. `cns` still names the INI constants file even if all gameplay states are ZSS.

| Loading behavior | What it means for authors |
|---|---|
| Primary → numbered additional files → CMD states → common | Don't expect a later ZSS move to override one defined earlier. |
| Duplicate state numbers in a single ZSS file are errors. Positive states across files are first-wins. | Renumber moves and fix callers rather than relying on overrides. This also applies to state `0`. |
| ZSS negative-state bodies can append in file order. Mixing a CNS and ZSS body under the **same negative state number** is rejected. | Mixing languages is fine for different state numbers. When moving `-1` to ZSS, remove the corresponding CNS `-1` body. |
| Functions are visible across loaded ZSS files for that character; the first definition by load order wins. | You can put shared helpers in a function-only `.zss` file and refer to functions defined later. Use distinct names; duplicate function names within a file are errors. |

Normal states have the usual entry and tick behavior. `-1`, `-2` and `-3` follow the same character state passes as CNS. The engine also recognizes a ZSS `-4` as an own-state round-level pass, including when the actor is in another character's custom state if selected by that pass. Negative headers don't apply the ordinary state-entry properties. Don't put unconditional move transitions in a background state.

## Syntax and a first move

- `#` starts a comment outside a double-quoted string. `;` is a separator or terminator, **not** a comment. Quoted text stays on one line; don't use `\"` to escape a quote in it. Strings are supported in specific literal fields, not as general values.
- `[StateDef 210; type: S; ...]` declares a state. Properties use `key: value`, separated by semicolons, inside the brackets. End the header on its own line. The body follows until the next top-level header or end of file; it has no outer braces of its own.
- `Controller { key: expression; ... }` runs one controller when execution reaches it. Unknown controller or parameter names are errors. There is no semicolon after a controller or block's closing `}`.
- End numeric assignment and call statements with `;`. Put conditions in `if`/`else if`/`else` blocks, not in controller `trigger1` keys. Braces are required, including for single-statement branches.

This is the [CNS strike example](CNS_SCRIPTING.md#a-complete-move-command-animation-hit-and-exit) in ZSS. It still needs the finite action `210`, a `Clsn1` on element 2, an opponent hurt box to hit, and an idle state `0`. Use a state number not defined elsewhere in the character.

```zss
[StateDef 210; type: S; movetype: A; physics: S; anim: 210; ctrl: 0; velset: 0, 0]
if AnimElem = 2 {
    HitDef {
        attr: S, NA;
        damage: 35, 0;
        hitflag: MAF;
        guardflag: MA;
        pausetime: 8, 8;
        ground.type: High;
        ground.slidetime: 10;
        ground.hittime: 12;
        ground.velocity: -3, 0;
        air.velocity: -2, -3;
    }
}
if AnimTime = 0 {
    ChangeState { value: 0; ctrl: 1; }
}
```

You can keep the existing CNS `[Statedef -1]` command dispatcher and transition to `210` from there. If dispatch is already in ZSS, add this **inside** its existing `-1` body, after defining `example_strike` in the CMD:

```zss
if RoundState = 2 && Command = "example_strike" && StateType = S && Ctrl {
    ChangeState { value: 210; }
}
```

`ChangeState` or a similar terminating controller stops the current body's remaining statements, even if called inside a function. The engine can run the new state in the same tick. To translate compound CNS triggers, AND the `triggerall` checks and put the alternative numbered groups in parentheses: `common && ((a && b) || c)`. Keep action order and don't assume that a mechanical rewrite will preserve side effects.

Entry fields supported here are `type`, `movetype`, `physics`, `anim`, `ctrl`, `velset`, `sprpriority`, `facep2`, `juggle`, `poweradd`, `hitdefpersist`, `hitcountpersist` and `movehitpersist`. Type/move/physics use the same literal letters as CNS. Body locals are not available in headers; compute local-dependent values in the body instead.

## Expressions, locals and functions

Use M.U.G.E.N expression operators: `=` compares; `:=` writes to a supported variable target such as `var(10)` or `fvar(2)`. Keep guards simple. Unlike legacy CNS, ZSS body `&&` and `||` **short-circuit**. The comparison and redirection syntax is still M.U.G.E.N's (`Time = [0, 5]`, `enemynear, StateType = A`); not every Ikemen trigger or redirect is implemented. An undefined value (*bottom*) is false in a numeric guard. A nonzero integer or nonzero, non-NaN float is true. `Cond` evaluates only the selected branch.

```zss
[StateDef 211; type: S; movetype: I; physics: N]
let speed = 2.5;
if Time > 3 {
    let speed = 1.0;
}
VelSet { x: $speed; }
var(10) := Time;
```

`let name = expression;` declares or updates a numeric local. Read it as `$name`. Names are case-insensitive; use ASCII letters, digits after the first character, and underscores. A block does not make a fresh local frame: the `let speed` inside `if` updates the same `speed`. A local declared only on a branch that wasn't executed can still be undefined when read. Initialize before branching when every path needs a numeric result. State locals are fresh per body invocation and not retained from one tick to the next. Use CNS `var`/`fvar` or a ZSS map when you need longer-lived storage.

```zss
[Function pair(x, y) first, second]
let first = $x;
let second = $y;

[StateDef 212; type: S; movetype: I; physics: N]
let forward, vertical = call pair(2.5, -1);
VelSet { x: $forward; y: $vertical; }
```

A function header names its arguments and then its return slots after `)`. There's no `return` statement: assign to the declared return names and reach the end of the function. Arguments are evaluated left to right. The callee has its own locals and cannot read the caller's frame. Results are numeric; unassigned result slots stay undefined. Use `let _, y = call pair(2.5, -1);` to discard one result, or `call pair(2.5, -1);` to discard them all. `call` is a statement (or the right-hand side of a `let` result binding), not a general expression. If binding results, match the declared result count. Unknown functions and count mismatches are runtime warnings and the call is skipped before its arguments are evaluated. Recursion is possible, but bounded; use it only with a clear base case.

## Control flow, persistence and hitpause

```zss
[StateDef 213; type: S; movetype: I; physics: N]
if Time = 0 {
    let total = 0;
    for i = 1; 5 {
        if $i = 3 {
            continue;
        }
        let total = $total + $i;
    }
    var(11) := $total;  # 12
}
```

| Form | Rules |
|---|---|
| `{ ... }`, `if expr { ... } else { ... }`, `else if` | Execute in order, selecting one branch. Use a standalone group to attach an attribute to multiple statements. |
| `while expr { ... }` | Reevaluate the condition before each iteration. Update the value the condition depends on. |
| `for i = start; end; step { ... }` | All three range expressions are evaluated on entry and converted to integers. Bounds are inclusive; default step `1`, use a negative step when descending. `$i` reads the counter. `for start; end { ... }` is the form without a named counter. Avoid step `0`; it cannot naturally run past the bound. |
| `break;`, `continue;` | Exit or advance the innermost loop in the current function/state body. `break;` is not a standalone switch command. |
| `switch expr { case value1; value2: ... default: ... }` | Cases are tried in order; first match wins without fallthrough, even if empty. A default is optional and only runs if nothing matched. The header can be reevaluated for each comparison. Store `Random` or an expression with side effects in a local before switching. |

```zss
[StateDef 214; type: S; movetype: I; physics: N]
let phase = var(12);
switch $phase {
case 1; 2:
    VelSet { x: 1; }
default:
    VelSet { x: 0; }
}
```

`persistent(0) if condition { ... }` runs the selected branch once per state entry when it first passes. `persistent(n)` for `n` from `1` to `255` sets a repeat interval; beneath an outer branch, the counter only advances when the gate is reached. Place it on an `if`, group or controller in a nonnegative state. Don't use it in functions or negative states, or depend on loop/switch persistence semantics. `ignorehitpause { ... }` lets that group run during hitpause; you can combine it with a condition or a persistence gate. Ordinary unmarked state statements are skipped during hitpause. A function reached by an active call executes its body, so gate the **call** if it must run during hitpause. Test with a real hit; an ordinary paused match and hitpause are not the same thing.

```zss
[StateDef 215; type: S; movetype: I; physics: N]
persistent(0) if Time >= 2 {
    var(13) := 1;
}
ignorehitpause if HitPauseTime > 0 {
    DisplayToClipboard { text: "hitpause=%d"; params: HitPauseTime; }
}
```

## Numeric maps and AI

`aiLevelF` is a float-valued AI trigger in ZSS. It uses the acting player's AI level (zero for a human in normal play), not the global difficulty setting. The normal CNS `AILevel` remains available.

`mugenVersion(major)` and `mugenVersion(minor)` report the character's M.U.G.E.N version, matching Ikemen's trigger of the same name. Both are integers. They read the *redirected* player, so `enemy, mugenVersion(major)` compares the opponent's version, and the value is read at evaluation time, not when the file was compiled:

```zss
if mugenVersion(major) = 1 && mugenVersion(minor) = 1 {
    ; M.U.G.E.N 1.1 path
} else if mugenVersion(major) = 1 {
    ; M.U.G.E.N 1.0 path
} else {
    ; WinMugen path
}
```

The bare form `mugenVersion` is the version as a float, `major + minor / 10` — so `1.0`, `1.1` and `0.5` for WinMugen. It is what the stock `common1.cns.zss` uses, and `mugenVersion < 1.0` is the usual WinMugen test. Both forms work:

```zss
if mugenVersion >= 1.0 {
    ; M.U.G.E.N 1.0 or 1.1
}
```

Only exactly `1.0` and `1.1` keep their parts. Everything else normalizes to WinMugen, `major 0` and `minor 5`: a missing or absent `[Info] mugenversion`, `0.98`, a date-style value, or any version the engine does not know. Write `mugenVersion(major) = 0` rather than testing for a specific WinMugen minor if you only mean "not 1.x".

The DEF components are read as separate integers, as Ikemen does, so two spellings are not what a decimal reading suggests: `1.10` is major 1 and minor **10** (WinMugen, not 1.1), and `1.01` is major 1 and minor **1** (1.1). `1.1`, `1.1.5` and `01.1` all report 1.1. This normalization belongs to the trigger alone; the engine's own compatibility checks still use the raw parsed `mugenversion`.

A character with no loaded data reports `0` for both parts. The name is ZSS-only: the legacy CNS parser still rejects `mugenVersion` as an invalid trigger.

Use maps for named numeric storage across ticks. Defaults are optional literals in the character DEF:

```ini
[Map]
charge = 0
scale = 1.5
```

```zss
# Inside a state body:
if Time = 0 {
    MapSet { map: charge; value: 0; }
}
if Time > 0 && Ctrl {
    MapAdd { map: charge; value: map(scale); }
}
```

`map(charge)` reads the current player's value, then its default if no override exists, then zero if neither exists. Static quoted keys such as `map("charge")` are also accepted; keys are case-insensitive. `MapSet` replaces and `MapAdd` increments the named value; `MapReset {}` clears all overrides for the executing player, revealing defaults again. Players don't share overrides. Helpers start with an empty map instead of inheriting parent defaults or writes. Ordinary round reset does not clear these maps; explicitly reset them if your mechanic needs it. Keys are capped at 63 ASCII characters and maps at 256 entries per bank. Dynamic/indexed or string-valued maps, direct `map(key) := value`, other-player map mutation and selective reset options are outside this profile.

## Controller and compatibility reference

The names below are recognized by the current bridge, **not** a promise that every Ikemen parameter for those names works. The exact allowed keys are in [`src/zss_controller.c`](../src/zss_controller.c); contextual parsing and execution are in [`src/sctrl.c`](../src/sctrl.c).

| Area | Controllers |
|---|---|
| State and animation | `ChangeState`, `SelfState`, `StateTypeSet`, `CtrlSet`, `ChangeAnim`, `ChangeAnim2`, `Turn`, `SprPriority`, `Null` |
| Movement | `VelSet`, `VelAdd`, `VelMul`, `PosSet`, `PosAdd`, `PosFreeze`, `Gravity`, `ScreenBound`, `Width` |
| Combat and targets | `HitDef`, `HitBy`, `NotHitBy`, `HitOverride`, `ReversalDef`, `DefenceMulSet`, `HitVelSet`, `HitFallSet`, `HitFallVel`, `HitFallDamage`, `FallEnvShake`, `TargetBind`, `TargetFacing`, `TargetLifeAdd`, `TargetState` |
| Visuals and pauses | `AfterImage`, `AfterImageTime`, `PalFX`, `BGPalFX`, `AllPalFX`, `Explod`, `GameMakeAnim`, `MakeDust`, `EnvShake`, `RemapPal`, `Pause`, `SuperPause`, `AssertSpecial` |
| Sound and output | `PlaySnd`, `DisplayToClipboard`, `AppendToClipboard`, `ClearClipboard`, `PrintToConsole`, `Dialogue`, `ForceFeedback` |
| Storage | `VarRangeSet`, `MapSet`, `MapAdd`, `MapReset`; use `var(n) := ...` for ordinary assignment |

Examples of intentional limits:

- `Explod` and combat/effect controllers accept specific parameter subsets. Depth gameplay is not implemented. The special `Pos Z` read is zero, not a real third axis. Where the Explod position schema permits a third component, use literal zero or the supported pure zero-depth read.
- `AssertSpecial` accepts the supported M.U.G.E.N flags plus `nocrouch`, with literal `flag`, `flag2` and `flag3`; it does not accept arbitrary Ikemen flags or dynamic flag expressions. `nocrouch` stops automatic crouch, not a scripted state change, and does not erase down input.
- `Dialogue` accepts specific literal text fields but has no dialogue UI in the M.U.G.E.N motif. `ForceFeedback` does not provide rumble. Neither is proof of full Ikemen compatibility.
- If a controller is missing from the bridge, wrapping it in `if 0` won't help: all branches are parsed. Keep unsupported behavior in a separate CNS state when the CNS engine has an equivalent. Verify even accepted controllers with local-driven parameters and real gameplay before shipping.
- Source files are bounded to 1 MiB, 64 states, 64 functions and 1,024 body nodes per file. Short expressions are easier to debug and must fit the shared expression compiler (128-token budget). The runtime bounds calls to 32 nested function activations, individual loops to 2,500 iterations and work to 100,000 steps per body run. These are safety limits, not recommended script sizes.

## Test and troubleshoot

Use a small character copy and change one loaded state at a time. If the build reports `ZSS scripting is not enabled in this build`, it was made with `--no-zss` (`MUGEN_ZSS=0`) and drops every character that names a `.zss` file; rebuild without it. Run a quick match from the game directory, for example `mugen-win32.exe -p1 example -p2 kfm`, or use the corresponding Linux binary. Read the first `ZSS file:line:column: message` error and fix it before chasing subsequent failures. Log locations are one-based. For a bounded state-body trace set `MUGEN_ZSS_TRACE=1` before launching; remove it after debugging. For values, use `DisplayToClipboard` in debug mode or `PrintToConsole` with a matching `text` format and `params` list.

| Symptom | First check |
|---|---|
| No ZSS load or the old move still runs | DEF state-slot path and extension, filename case, primary/additional load order, and a duplicate positive state earlier in the character. |
| `Expected ...` near a brace or next header | Missing statement `;`, stray `;` after `}`, a `;` used as a comment, or a body statement on the same line as its header. |
| Controller or parameter rejected | Check the bridge and the precise allowed keys; ZSS `trigger1`, an Ikemen-only controller, or unsupported parameter forms will not be ignored. |
| A local is undefined or the call is skipped | Verify `$` on reads, initialization on every path, function signature and loaded files. Don't rely on a previous tick's local value. |
| Loop or state stops unexpectedly | Look for the diagnostic budget limit, non-progressing loop, same-tick transition cycle or a state-changing controller that stopped the rest of the body. |

For engine contributors, the [lexer](../tools/test_zss_lex.sh) and [controller/program](../tools/test_zss_controller.sh) host checks are useful first gates. The [pinned KFM fixture](../tools/fixtures/zss_kfm.json) is a broader, original-asset regression test, not a claim about arbitrary Ikemen characters or every platform:

```sh
# From the repository root with a complete test game tree and the Linux build dependencies:
python3 tools/fetch_zss_kfm.py
python3 tools/fetch_zss_kfm.py --check
sh tools/test_zss_kfm.sh -j4
```

The fetcher verifies the pinned files and refuses to overwrite modified fixture files. The integration gate tests native Linux movement and combat with the pinned character. Also test your own moves with both facings, hit/guard/whiff, hitpause, custom-state transitions, helpers, round resets and the target build on which you plan to distribute them.
