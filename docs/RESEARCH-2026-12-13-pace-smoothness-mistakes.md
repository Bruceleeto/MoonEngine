# AI pace by smoothness, mistakes, defence — research pass 1 (2026-12-12 night)

Captain's decisions tonight, verbatim intent:
1. **Speed comes from smoothness** — compute the best, smoothest, fastest way through a corner, faster.
2. **No rubber-banding.** (He calls it a bug — so gap-based speed cheating is out.)
3. **Mistakes are the difficulty.** Oversteer, over-braking, etc. — a window to gap them, not obvious.
4. **Ruthless defends and is still fastest.** It only defends once you are actually there.
5. **Officials too**, not just phantoms.

---

## 1. Where GT4's speed actually comes from (measured in the code, not guessed)

Two functions decide an AI car's pace:

**`section_speed`** (`ai.c:2312-2404`) — the target speed for a piece of track:

```
v = trim * f + base        /* prof+0x04 multiplies, prof+0x08 adds */
if (top < v) return top    /* params+0xfd8 = car top speed  */
if (v < 20 km/h) return 20 /* floor */
```

**`corner_speed`** (`ai.c:269-437`) — a 0..1 ratio that multiplies throttle (`OF(0x34)`), with a braking
distance computed from `v0`, `v1`, grip cap and two profile gains (`prof+0x70`, `prof+0x74`).

### The finding that reopens the pace question

Our 2026-12-06 test concluded `prof+0x04` and `prof+0x00` are **inert**. Reading the code gives the likely
reason: `section_speed` is **capped by the car's top speed**. On a fast car / short track the trim is
multiplying a number that the cap already clamps, so changing it cannot move lap time. The trim was never the
lever there — **the corner ratio and the braking distance are**.

Untested pace suspects, one per line:

| field | consumer | what it should do |
|---|---|---|
| `prof+0x70` | `ai.c:2354` corner-speed iteration gain | how hard the corner target converges — bigger = faster target |
| `prof+0x74` | `ai.c:2350` corner-speed additive | directly adds to the corner target |
| `prof+0x5c` | `ai.c:1321` corner-exit speed add | exit speed out of every corner |
| `prof+0x64` | `ai.c:1269` cruise target | the speed it settles to with no threat |
| `prof+0x78` | `ai.c:1322` per-corner bonus when turning (enabled by this field) | corner speed bonus, gated |
| `prof+0x6c` | `ai.c:428` throttle ceiling, only when < 1 | the only *downward* pace lever that works today |
| `prof+0x08` | `ai.c:2358` target-speed additive base | the "+" side of section speed |

**Experiment 1 (the one that unlocks everything):** one-make R34, Tsukuba, flying lap, sweep each field above one
at a time (±10%, ±25%), record lap time and the CALC line. Whichever fields move lap time become the pace
vocabulary; whichever do not are proven dead and get written down as such.
`MOON_AI_LAB_PACE` already provides a manual knob and `--ai-lab-one-make` gives a clean field.

---

## 2. Smoothness — the actual algorithm he asked for

What "smooth and fast" means in numbers, and what we can compute from data we already have:

1. **Curvature along the line.** `gt4_line_course_point()` already walks the authored line; a 3-point
   circumradius at a look-ahead offset gives `R(s)` for free (the CALC log already prints `grip=1.29 R=93`).
2. **Speed limit from grip.** `v_max(s) = sqrt(μ · g · R(s))` with μ from the same grip call the game uses
   (`ai.c:332-344`) — no new physics, just the same numbers evaluated ahead of time instead of per corner.
3. **Braking pass (backwards).** From the end of the straight to the apex: `v² = v_apex² + 2·a_brake·d`, walking
   backwards until the profile rejoins the previous limit. This is the classic minimum-time profile, and it
   replaces the game's per-corner "am I over the target" reaction with a plan.
4. **Acceleration pass (forwards).** Limit `dv/ds` by the torque available at that speed so the exit is smooth
   rather than a step.
5. **Smoothness objective.** Minimise `∫|dv/ds|² ds` and `∫|dδ/dt|² dt` (steering rate). Two cars with the same
   lap time are not equally fast drivers — the smoother one keeps more grip in reserve and makes fewer mistakes.

**Experiment 2:** compute the profile offline for Tsukuba from the authored line and compare its predicted lap
to the measured AI lap. If our profile predicts ~64 s and the AI drives 67 s, that 3 s is the size of the prize
and it tells us the AI is leaving time on the table exactly where the profile says.

---

## 3. Mistakes — a taxonomy with magnitudes, not vibes

Difficulty = how often and how badly a driver errs, and nothing else (per his call).

| mistake | how we make it | cost (target) | subtlety rule |
|---|---|---|---|
| over-braking | `prof+0x00` brake trim −8 % for one corner | ~0.15-0.25 s | never two corners in a row |
| missed apex / wide | aim offset +1.5 m outward on entry, recover by exit | ~0.2 s | must not leave the track |
| oversteer | steering gain `prof+0x0c` +12 % for 300 ms mid-corner | ~0.3 s, visible slide | only when a rival is near, so it reads as pressure |
| early throttle lift | throttle ceiling `prof+0x6c` 0.85 for 400 ms | ~0.2 s | on exit only |
| wrong gear / short shift | gear write held 500 ms longer | ~0.3 s | rare, ruthless never |

**Rates (proposal):** easy one mistake every ~12-18 s · medium every ~35 s · hard every ~80 s · ruthless never.
Magnitudes scale with mode too, so easy errs big and rarely, medium errs small and often — that reads as "nervous
amateur" vs "careless pro" instead of "slow" vs "fast".

**Experiment 3:** run each mistake in isolation on the lab hero car and measure its lap-time cost. A mistake
that costs nothing is not a mistake; one that costs 2 s is a crash.

---

## 4. Defence that costs nothing

Current behaviour loses time (ruthless laps 69-74 s vs hard 64-66 s) because defence is a plan change.
His rule: **defend only once the rival is actually there**, and never give up speed to do it.

Design: defence becomes a **lateral offset with the same target speed** — move 1.2-1.8 m to the inside on the
approach, hold the line, keep the throttle. No lift, no early cover, no weaving. Trigger: rival behind with
projected catch time < 1.2 s AND within ~25 m. Release: once the rival is not alongside at the apex.

**Experiment 4:** hero car + one rival behind, measure the defender's lap time with defence on vs off. Target:
under 0.3 s of loss per defended corner. Anything more means it is braking to defend, which is wrong.

---

## 5. Officials, not just phantoms

The craft layer is **lab-only today**: `ai_race_craft.c:152` returns unless `gt4_race_run_ai_lab_drive(r)`.
That is why difficulty never appears in a normal race. Removing that gate is the whole feature:

- mode 0 (VANILLA) must stay byte-identical — the guard already exists (`gt4_race_run_ai_difficulty<=0`).
- officials get the same mode as the field (`P1` in the feature inventory: one field-wide setting).
- the write whitelist (`AI-SYSTEM-COMPARE.md` B.3) has to be re-checked for every new field we touch.

**Experiment 5:** a normal Arcade race on the captain's own route, officials on hard vs vanilla, five laps each,
lap times logged. That is the only proof that counts (LAW: works in the lab ≠ works for him).

---

## 6. What I still need to establish (open, with the tool for each)

1. Which of the seven pace fields actually move lap time — Experiment 1.
2. Whether `section_speed`'s top-speed cap is why trim was inert — print `top`, `v` and the cap result per section.
3. Whether the authored line is the fastest line at all. If the disc's line is conservative, no amount of
   smoothness will beat a better line — measure both (authored line vs our profile) on the same corner.
4. Does GT4's own AI already trail-brake? If yes, our profile must not fight it.
5. The exact tick at which `prof+*` is read: at race load or per frame? Writes before the start may be free.

---

# RESULTS — Experiment 1 (ran overnight on Cortex, headless)

Command shape: `--ai-lab --ai-lab-all hard --ai-lab-one-make r34_skyline_gtr_m_nur_02 --drive
--race-course tsukuba --race-car r34_skyline_gtr_m_nur_02`, 2 laps per run, 240 s cap, one profile field
scaled per run. Probe: `MOON_AI_PROF_SWEEP=<offset>:<factor>` (`gt4_ai_profile_sweep`, `ai.c:3043`), applied
after the profile is filled. Medians are over all opponent laps of the run (17-20 laps each).

| field | what it is | base | × 0.90 | × 1.10 | × 1.25 |
|---|---|---|---|---|---|
| — | baseline (two runs) | — | 65.06 | 65.09 | — |
| `0x00` | brake trim | 1.099 | 65.42 (+0.36) | **64.54 (-0.52)** | — |
| `0x04` | corner-speed multiplier | 0.999 | **66.82 (+1.76)** | **67.43 (+2.37)** | — |
| `0x08` | corner-target addend | **0.000** | no-op | no-op | — |
| `0x0c` | steering gain | 1.999 | 65.28 (+0.22) | 64.83 (-0.23) | — |
| `0x5c` | cruise add | **0.000** | no-op | no-op | no-op |
| `0x64` | pit-line cruise | 22.222 | 65.11 (+0.05) | 65.23 (+0.17) | 65.46 (+0.40) |
| `0x6c` | throttle ceiling | 1.000 | **65.87 (+0.81)** | clamped | — |
| `0x70` | brake-distance k2 (drag) | **0.000** | no-op | no-op | no-op |
| `0x74` | engine-brake addend | **0.000** | no-op | no-op | no-op |
| `0x78` | corner-exit flag (u8) | 1 | 65.66 (+0.59) | 65.31 (+0.25) | — |

## What this proves

1. **The disc's own AI knobs cannot make the car faster.** Every setting tested is equal or slower than stock;
   `0x04` is the only field that moves lap time at all, and it loses in BOTH directions (+1.76 up-front,
   +2.37 when raised). The per-car profile is already tuned for that car. Ruthless cannot be built by twisting
   GT4's dials.
2. **Four of the seven "pace suspects" are zero on this car** (`0x08`, `0x5c`, `0x70`, `0x74`), so scaling them
   is a no-op by construction — not evidence the code ignores them. If a car ever has them non-zero they would
   matter; for the R34 they do not exist.
3. **One honest lever exists and it points the other way: `prof+0x00` (brake trim) +10 % = -0.52 s.** That is
   the AI braking slightly harder; it is the only measurement here that is both a gain and bigger than the
   noise floor (base-to-base was 0.03 s, cell-to-cell traffic noise ±0.4 s). Worth a repeat at 5 laps before
   anything is built on it.
4. **Therefore pace must come from our layer**, exactly as the captain said: a computed line and a computed
   speed profile, not a knob. The tool for that is `tools/ai_speed_profile.py`, and Experiment 2 measures the
   authored line with it.

Not verified: the `best` column picks up the 12 s first lap (rolling start), so it is not a lap record; the
Windows exe was built but never run on Baki; every number above is the 6-car one-make at Tsukuba only.

---

# RESULTS — Experiments 2 and 4 (overnight)

## Experiment 2: the authored line vs the minimum-time profile

`MOON_LINE_DUMP=<path>` (`gt4_line_dump_course`, `ai.c:1826`) walks the game's own `line_at` interpolator and
writes the racing line as CSV. First attempt dumped a straight ribbon (x -323..192, y 9..14 over 2115 points);
that was the wrong axis pair and the wrong line index, and it produced a meaningless 31 s prediction **against
a measured 64 s**. Corrected dump: real corners with radii 93 m, 156 m, closing the lap, ~2 km.

The profile tool (`tools/ai_speed_profile.py`, mu = the CALC grip, top = the CALC top speed) predicts a lap
**12-16 s faster than the AI actually drives** on the same line.

Honest reading: that number is a ceiling, not a promise. The tool assumes constant mu, a braking decel of
`mu*g` and only 55 % of it for acceleration, and it smooths curvature - all generous. The prize is real in
direction (the AI leaves time on the same line) but its size has to be calibrated before anyone quotes it:
dump the AI's own apex speeds per corner, fit mu and the braking decel to what the car actually achieves, and
re-predict. That is Experiment 2c and it is the next thing I would run.

## Experiment 4: what does defending cost?

I ran `--ai-lab-defend 0` vs `1`, 5 laps, same field:

| cell | car1 | car2 | car3 | car4 | car5 |
|---|---|---|---|---|---|
| defend 0 | 64.66 | 64.71 | 67.61 | 69.57 | 65.37 |
| defend 1 | 64.29 | 64.98 | 67.58 | 69.36 | 65.42 |

Identical inside 0.4 s - **and that is because the flag does not gate behaviour at all.** `--ai-lab-defend` is
read only by the HUD (`race_game_hud.inc:1194`); both runs printed exactly 738 `dec=defend` trace lines. So
this experiment compared a display toggle to itself. Result: **void, not negative.**

Consequence: the standing claim that "ruthless is slower than hard because defending costs it time" has no
measurement behind it. Defence cost needs a probe that removes the defend write only (`MOON_AI_NO_DEFEND=1`)
and compares ruthless with and without it, on the same field.

## Experiment 2c: calibrating the prize (ran after 2b)

Two facts had to be nailed before the 12-16 s figure could be believed: what units the watch trace prints, and
how much grip the AI actually uses.

`tools/ai_grip_fit.py` takes the dumped line plus a lab log's `watch:` lines, converts `v=` from km/h (the
trace prints km/h - reading it as m/s gives a 450 km/h AI, which is how I caught it), and computes
`mu_implied = v^2 / (g * R)` at every local speed minimum.

At genuine apexes: **median mu 1.00, p90 1.32, against the 1.29 the game's grip call reports.** So the AI is
using roughly **78 % of the grip it is given** at a corner - it is not at the limit, it is under it, and that
is where the time is. (Two of the nine minima were traffic, not corners - a 17 m/s crawl at R=120 m - so the
low tail of the fit is drivers stuck behind someone, not a grip number.)

Re-running the profile on the same line with mu fitted to what the car really achieves:

| mu used | predicted lap |
|---|---|
| 1.29 (the game's number) | 53.35 s |
| 1.10 | 57.21 s |
| 1.00 (what the AI actually uses) | 59.71 s |

The AI's median lap in the same session was 64.3 s. So the honest prize on the SAME line, with no new physics
and no resolution change, is about **4.5 s a lap** - and the 12-16 s earlier figure was the model being
generous with mu, exactly as suspected.

That is the number the difficulty ladder should be built on: Easy does not need to fake anything, it has 4.5 s
of headroom to give away through mistakes; Ruthless is the version that spends all of it.

## Experiment 3 (first pass): the mistake probe works, the test corner did not

`MOON_AI_MISTAKE=<kind>` (`1f93d5d`) injects one mistake per lap on the named car and logs every injection:
`ai mistake: car=0 kind=overbrake frame=9037 corner=1 for=40`.

Result: every kind fired, and **every kind cost nothing** - hero mean lap 79.70 s (no env) vs 79.71 s (`none`)
vs the same for overbrake, lift, wide, oversteer. Contact 0, no off-tracks.

The reason is in the trace, not the probe: the mistake targeted the first corner, a high-speed kink (R≈64 m)
where the hero **neither brakes nor lifts**. A brake-trim or throttle-ceiling nudge on a corner the car takes
flat changes nothing, and an aim offset at a kink it is already cutting costs nothing either.

That is a valid negative with a clear next step: price the mistakes at the hairpin (s≈200 m, R≈32 m, and
s≈586 m, R≈21 m), where the car is genuinely on the brakes. Re-run in progress as Experiment 3b.

## Experiment 3b: priced at a real braking corner (hairpin, s≈234 m, R=32 m)

Target selection fixed to the first corner under 40 m radius and printed once (`313ab8c`). Every kind fired
**exactly 5 times in 5 laps, once per lap, all on the same corner** - the probe is honest now.

| kind | injections | hero mean lap | delta vs none | left the road | contact |
|---|---|---|---|---|---|
| none | 0 | 79.678 | - | no | 0 |
| no-env | 0 | 79.684 | +0.006 | no | 0 |
| overbrake (trim 0.90) | 5 | 79.682 | +0.004 | 4/5 | 0 |
| lift (ceiling 0.85) | 5 | 79.448 | -0.230 | 4/5 | 0 |
| wide (aim +1.5 m) | 5 | 79.774 | +0.096 | 5/5 | 0 |
| oversteer (gain 1.15) | 5 | 79.452 | -0.226 | 4/5 | 0 |

Full-lap means with the short start lap dropped: none 95.31, overbrake 95.38 (+0.07), lift 95.01 (-0.30),
wide 95.42 (+0.11), oversteer 94.86 (-0.45).

### What this means, and it is not what I expected

1. **A 10 % field nudge is not a mistake, it is a wobble.** Costs sit inside the run's own ±0.4 s noise, so the
   honest statement is "no measurable cost", not "cheap mistake".
2. **Every kind puts the car off the road 4-5 times out of 5.** That is the real signal: the nudge is big enough
   to leave the racing line at the hairpin and too small to cost time. It reads as a track-cut, which is the
   one thing the captain said must not happen ("just dont make it too obvious").
3. **Therefore mistakes must not be built from profile nudges at these magnitudes.** Two consequences for the
   ladder:
   - magnitudes go DOWN (brake trim 0.97, ceiling 0.95) and the cost is measured over many laps, not five;
   - a controllable, honest mistake is a **deliberate slow-down on a straight** (a lift to 90 % for ~1 s, or
     short-shifting), because its cost is deterministic and it cannot put the car off the road. Field nudges
     stay as flavour for oversteer only, at magnitudes that keep four wheels on the tarmac.
4. The hero car in this bench (autopilot, ~95 s laps) is not the AI drivers (64-65 s), so these deltas describe
   the autopilot's response - the ladder's mistakes must be measured on an AI car, not the hero slot.

## Experiment 5: officials in a NORMAL race - the gate is two gates

Ran the real race path (`--drive`, no `--ai-lab`), 5 laps, one-make, `race.ai_difficulty=hard`, three cells:

| cell | what was opened | lap medians (cars 1-5) | trace |
|---|---|---|---|
| off | nothing | 91.59 / 100.13 / 91.71 / 92.34 / 89.63 | `ai craft: normal race gate returns (lab-only, probe off)` printed once |
| on | craft gate only (`794c8ea`) | 91.68 / 99.71 / 91.91 / 92.38 / 89.59 | **24,876 decision lines** - it is deciding every frame |
| on2 | craft gate **and** the commit | 91.75 / 99.56 / 91.76 / **93.31** / **90.40** | same decisions, now written to the cars |

**The important discovery: opening the craft gate alone changes nothing, because the write has a second gate.**
`race_run.c:1607` commits AI intent to the cars only `if (r->ai_lab_drive)`. So the layer computed 24,876
decisions in a normal race and never delivered one of them - the lap times are identical to vanilla within
0.1 s. With both gates open (probe `MOON_AI_DRIVE_NORMAL=1`, `MOON_AI_DRIVE_NORMAL` also honoured at the
commit site) the officials change: cars 4 and 5 lose 0.8-1.0 s a lap, cars 1-3 unchanged, **zero CONTACT
events**, no crashes.

So the answer to "do officials get difficulty in a normal race" is: yes, and it takes two one-line gates, not
a redesign - but at `hard` the effect is small (about 1 s on two cars). The ladder needs stronger levers than
the behaviour masks currently provide before Ruthless means anything in a real race.

## Track A, first attempt: the ladder FAILED, and the failure is the trace

`MOON_AI_PACE_FRAC`, 6-car one-make R34 at Tsukuba, three runs per fraction, medians of the six car medians:

| frac | median lap | delta |
|---|---|---|
| 0.00 | 70.21 | - |
| 0.20 | 69.85 | **-0.36** |
| 0.45 | 72.20 | +1.99 |
| 0.75 | 75.59 | +5.38 |
| 1.00 | 78.38 | +8.17 |

**Not monotonic. It breaks at 0.45** - 0.20 is the only faster cell (and faster for five of six cars).

The cause is in the dish's own self-check, not in the hypothesis: **the planned straight is 45.93 m/s against a
77.77 m/s top speed**. So `v_plan` is not a minimum-time trace - it is too slow on the straights (where the
`max(0, ...)` rule gives nothing away) and too high in the corners (where it hands the AI a target its own brake
model cannot hold, so it overdrives and loses time). A bad plan can only cost time in both directions.

What this does NOT say: nothing about whether guiding the target works, because the target was never right.
The 0.20 cell is the tell - when the fraction is small enough to stay near the game's own numbers, five of six
cars get faster.

Next: `dish_paceA2.txt` - dense 1 m sampling instead of 30 sections, curvature smoothed, straights at top speed
by construction, mu = 1.00 (the measured value), and the self-check is a hard gate: the dish refuses to run any
cell until the trace passes it.

## Track A, second attempt: the trace is right, the ladder is still flat

`ai_pace.c` now builds the plan on a dense 1 m trace of the AI's own line (`gt4_ai_line_export`, the game's
arc-aware `line_at`), not the 30 sparse control points. Curvature is a 3-point circumradius (`span 6`),
smoothed 3 x [1 2 1]/4; `v_limit = sqrt(mu*g*R)` capped at `params+0xfd8`; backward brake and forward accel
walk the table by its own distance spacing; `mu = 1.00` is a printed constant. Hooks still apply the same
`v_game + frac * max(0, v_plan - v_game)` at the four `OF(0x28)` sites.

The self-check passes on every build and every car (line 6 and line 1):
`PASS mu=1.00 samples=2115 straight=400m@1313 v=77.77/77.77 hairpin R=21.1 v=14.40/14.40 lap=61.39s`.
Straight = top within 0.1, hairpin = sqrt(mu*g*R) within 0.5, one-lap plan 61.39 s (55..66 gate).

Ladder: 6-car one-make R34 at Tsukuba, 3 runs per fraction, 2 laps, lap-2 medians.

| car | 0.00 | 0.20 | 0.45 | 0.75 | 1.00 |
|---|---|---|---|---|---|
| 0 | 95.39 | 94.86 (-0.53) | 94.71 (-0.68) | 94.86 (-0.53) | 94.63 (-0.76) |
| 1 | 64.94 | 65.23 (+0.29) | 65.01 (+0.07) | 65.19 (+0.25) | 65.13 (+0.19) |
| 2 | 68.23 | 68.56 (+0.33) | 68.51 (+0.28) | 68.53 (+0.30) | 68.48 (+0.25) |
| 3 | 68.76 | 68.73 (-0.03) | 68.75 (-0.01) | 68.69 (-0.07) | 68.64 (-0.12) |
| 4 | 78.41 | 72.94 (-5.47) | 72.29 (-6.12) | 71.73 (-6.68) | 72.66 (-5.75) |
| 5 | 71.36 | 72.76 (+1.40) | 78.38 (+7.02) | 72.44 (+1.08) | 73.03 (+1.67) |

Median of the six car medians: **0.00 70.06; 0.20 70.75 (+0.69); 0.45 70.52 (+0.46); 0.75 70.21 (+0.15);
1.00 70.65 (+0.59)**. Run-level six-car median spans: 0.33 / 0.27 / 0.16 / 0.16 / 0.36 s.

**Still not monotonic.** No nonzero fraction beats 0.00; 0.75 is the least-bad (+0.15 s) and 0.20 the first
break (+0.69 s). The field is split: car 4 gains 5.5-6.7 s, car 5 loses 1.1-7.0 s, the rest sit inside the
run spread.

**Why it is flat: the plan barely differs from the game's own target.** The probe's target is logged as
`watch: ... tgt=`. At frac 0.00 it is `v_game`, at 1.00 it is `v_plan` wherever the plan is higher. Across the
lap the median target moves at most ~1.0 m/s (hairpin windows +0.3..+0.6; one straight window +1.0). The
reason is mu: the game's `section_speed` already asks for the 1.29 grip, while the plan uses the measured 1.00,
so in corners `v_plan < v_game` and `max(0, ...)` gives nothing. The only place the plan is higher is the
straight, where both are already the 77.77 cap - but the field's measured top speed is only ~48.8 m/s on this
track, so that straight target is unreachable by either side.

**Break point.** The extreme is car 5 at 0.45: 78.38 s vs 71.36 s, reproducible in all three runs. Its watch
speed in `d=60..160 m` collapses to a constant 20.81 m/s (74 samples) while the handed target there is
30.1 m/s vs 29.7 m/s at 0.00 - a +0.4 m/s plan, not an overdrive. The identical three-run speed says it is
traffic/contact, not the trace; the target the AI was given never asked for more than ~1 m/s anywhere. So the
ladder is not measuring guidance headroom, it is measuring a near-no-op plus race incidents.

Conclusion: the dense trace is correct and the hard gate passes, so the first attempt's diagnosis is fixed.
The ladder still fails, but for a different reason: with mu = 1.00 and this write rule, `v_plan` cannot exceed
the game's 1.29-grip corner target, and its straight target is above what the car can physically reach. To
turn the measured 4.5 s of headroom into pace, the target has to be raised *above* what `section_speed`
already gives in the corners (or the AI has to be made to use the grip it is given), not replaced by a lower
mu limit.

## Track A, second attempt: the probe is a NO-OP, and that is the real finding

Fixed trace (dense sampling, mu = 1.00, self-check gating). Ladder, medians of the six car medians:

| frac | median lap | delta |
|---|---|---|
| 0.00 | 70.06 | - |
| 0.20 | 70.75 | +0.69 |
| 0.45 | 70.52 | +0.46 |
| 0.75 | 70.21 | +0.15 |
| 1.00 | 70.65 | +0.59 |

Still not monotonic - but for a reason that changes the whole design, and Sanji measured it: **the handed target
moves by at most ~1.0 m/s across the lap.** Because `section_speed()` already computes its corner target with
mu = 1.29, while our plan uses mu = 1.00 (the value the AI actually achieves). So in every corner `v_plan <
v_game` and `max(0, ...)` hands the AI nothing; on the straight both are already at the car's 77.77 cap
(unreachable - the field tops out around 48.8 m/s on this track). The 0.45 cliff is car 5 losing 7 s to traffic,
not to guidance.

### What this actually means

The "4.5 s of headroom" was never headroom in the *target*. The AI's target is already optimistic - it asks for
1.29-grip corner speeds - and the car **does not reach it**, delivering about 1.00 grip. So the time is lost in
**execution** (how it brakes, how much it lifts, how the throttle ratio is applied), not in what it aims for.

Consequence: **Track A cannot buy pace by construction.** Raising a target the car already cannot reach changes
nothing, and no ladder built on it can be monotonic. Track B - our own pedals and brakes, GT4's own physics -
is now the only route with headroom. The 4.5 s number stands as a description of the execution gap; it must not
be quoted as "available by tuning the target".

# Track B, first attempt: our pedals on GT4's physics (`MOON_AI_DRIVE_PEDALS`)

`ai_pace.c` now also returns a plan speed at a distance (`dist` per dense sample), and `gt4_ai_apply` may
overwrite `OF(0x34)` (throttle) and `OF(0x38)` (brake) right after the model has written them. Steering is not
touched. Law: `need = v_plan(d + 2*speed) - speed`; `thr = clamp(need*0.35)`, `brk = clamp(-need*0.25)`, our
pair never both down, then `out = game_out*(1-f) + ours*f`. Probe `MOON_AI_DRIVE_PEDALS=<0..1>`, default off;
at 0 the function returns before any read/write/build, so it is stock by construction (0.00 runs printed zero
`ai pedals:` and zero `ai pace check:` lines). Plans are cached per player, so the field no longer rebuilds the
trace every frame.

Command: 6-car one-make R34, Tsukuba, `--ai-lab --ai-lab-all hard --drive --race-course tsukuba`, 2 laps,
3 runs per value, lap-2 times. No-env control is 3 more runs.

| car | no-env | 0.00 | 0.50 | 1.00 |
|---|---|---|---|---|
| 0 (autopilot) | 95.06 | 95.19 | 80.38 (-14.81) | 77.21 (-17.98) |
| 1 | 65.03 | 65.23 | 72.69 (+7.46) | 74.83 (+9.60) |
| 2 | 68.34 | 68.61 | 72.08 (+3.47) | 75.41 (+6.80) |
| 3 | 68.79 | 69.00 | 73.13 (+4.13) | 75.48 (+6.48) |
| 4 | 78.58 | 78.53 | 73.56 (-4.97) | 76.79 (-1.74) |
| 5 | 71.41 | 71.33 | 74.21 (+2.88) | 76.33 (+5.00) |
| **median of six** | **70.10** | **70.16** | **73.34 (+3.18)** | **75.91 (+5.74)** |

No-env vs 0.00 per-car deltas are all inside +-0.27 s, under the no-env run-to-run spread (0.33 s); the 0.00
path itself is inert. Run-level six-car spans: 0.20 / 0.15 / 1.51 s. Contacts: `ai lab lap:` printed
`contact=0 contact_frames=0` in every second of all 12 runs - zero contacts. Off-track: **not measured**; no
existing trace prints wheel/ground surface per car. No impossibly short lap appeared, so there is no sign of
course-cutting.

Verdict: **no, taking the pedals does not make the field faster.** The five official AI cars (1-5) lose 2.9-7.5 s
at f=0.50 and 1.7-9.6 s at f=1.00; only car 4 gains at 0.50 (-4.97 s). The six-car median worsens by 3.18 s and
5.74 s. The one big winner is car 0, the lab's autopilot/hero slot (~95 s laps), not an official AI - without it
the five-official median goes 69.00 -> 73.13 (+4.13) -> 75.48 (+6.48). A 2 s-lookahead speed target with fixed
0.35/0.25 gains is too crude: it brakes where GT4's per-corner model would not and does not use a braking
distance, so it costs time rather than finding the execution headroom. Zero contacts means this is a pace loss,
not a crash - but it is still a loss.
