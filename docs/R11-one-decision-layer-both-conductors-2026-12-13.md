# R11 — one decision layer, both conductors, per car (2026-12-13)

R11 asked the craft/decision layer to run per **car** for officials (the real conductor) and the
phantom conductor's cars alike: same awareness, same overtake/defend/abort decision, same write-back,
resolving "who is ahead" across the merged field. Normal race, layer ON, 6+6, same car
(`MOON_PHANTOM_CAR_ALL=s500_63`), headless `--drive`. No pixel/captain-route claim.

## What was wrong (the file:line)

The awareness and the decision were already per car: `gt4_race_run_ai_aware` builds one merged table
(officials 0..cars-1, phantoms cars..cars+count-1, `ai_decision.c:217-263`) and the pair pass runs
across all of them, so `DECISION` events were already logged for phantom ids (6..11). The **write-back**
was not. `gt4_race_run_ai_intent/_intent_clear/_defend/_defend_release` each did
`if (id >= r->cars) return;` and resolved the car as `r->cond + ... + id*CAR_SIZE`
(`race_run.c:1798-1842`) — i.e. officials only. A phantom's `COMMIT`/`DEFEND` was logged but the
intent/defend write was dropped; only the lateral line writes (`c->car`, `gt4_ai_abort_pass(car)`)
already reached the phantom objects.

The phantom cars are **exposed** (`r->phantom_car[j]`, read by the awareness, stepped by
`gt4_step(r->phantom_cond)` at `race_run.c:3867`), so this is not the stop-rule blocker — the write
can reach them.

## The fix

1. `race_car_for_id()` (`race_run.c`) resolves a merged id to the official **or** phantom car object
   the same way the awareness orders them; the four helpers now use it, so intent/defend/release go to
   phantom cars too (native phantoms still return 0).
2. The phantom's pace target is owned by `phantom_bridge_update` (`race_run.c:3267`), not by the craft
   intent. It caps every near phantom to the car ahead's speed (`ai.c`'s 0x51 read). That cap is why
   officials — who can escape the sight cap by moving a line — pull away once decisions ship. So the
   bridge now reads the per-car craft decision (`ai_last_decision[]`, set by the craft loop) and **does
   not cap a phantom whose decision is OVERTAKE**. This removes a cap; it never raises a target (no
   speed boost, no rubber-band). With the layer off, `ai_last_decision[]` stays 0 = CRUISE, so the
   bridge is byte-for-byte the old one.

## Gates (measured)

Run: `--drive --race-course tsukuba --race-car s500_63 --window 1280x720`, options
`race.field_size=12 race.phantoms=1 race.ai_difficulty=medium`, `MOON_RACE_LAPS=5 MOON_RACE_SPEED=30
MOON_RACE_BSPEC=1 MOON_AI_DRIVE_NORMAL=1 MOON_PHANTOM_CAR_ALL=s500_63`, `MOON_CRAFT_LOG`,
`MOON_AI_LAB_TRACE`. Logs in `/mnt/ssd/tmp/opencode/` (`r11-on5b*`, `r11-on10*`, `r11-final5*`).
Lap times from the `watch:` stream (6-frame resolution); ids 1-5 = officials, 6-11 = phantom 0-5.

### Gate 3 — decisions per car, both sides (5 laps, `r11-on5b`)

| | 0 | 1 | 2 | 3 | 4 | 5 | total |
|---|---|---|---|---|---|---|---|
| officials `DECISION` | (player) | 53 | 181 | 68 | 239 | 96 | **637** |
| phantoms `DECISION` | 557 | 598 | 711 | 747 | 468 | 655 | **3736** |
| officials `COMMIT` | | 7 | 4 | 8 | 16 | 13 | 48 |
| phantoms `COMMIT` | 61 | 36 | 59 | 65 | 33 | 66 | 320 |

Both conductors take the same layer; no side is zero. Officials' counts run lower because the official
field spreads into clean air (car 1 had 6 decisions in one 10-lap run), while the six phantoms step as
a bunched pack — traffic, not a missing layer. **PASS.**

### Gate 4 — lap median within 1 % — **FAIL**

Pooled full-lap median, officials (0-5) vs phantoms (6-11):

| run | window | officials | phantoms | Δ |
|---|---|---|---|---|
| 5 lap (`on5b`) | all full laps | 97.25 | 98.75 | **+1.54 %** |
| 5 lap (`on5b`) | laps ≥2 (drop warm-up) | 97.25 | 98.25 | +1.03 % |
| 10 lap (`on10`) | all full laps | 97.45 | 98.90 | +1.49 % |
| 10 lap (`on10`) | laps ≥2 | 97.45 | 98.50 | +1.08 % |

Steady-state is ~+1.0-1.1 %, the full window ~+1.5 %: **not reliably inside 1 %.** For contrast, the
per-car write-back alone (no bridge change, `r11-on5`) was officials 96.35 vs phantoms 101.65 =
**+5.50 %** (pooled), `+6.56 %` laps≥2. So the write-back is what created the divergence the captain
feared, and the decision-aware bridge cuts it to the edge of 1 % — but does not cross it.

Mechanism: the official field is bimodal — clean-air cars lap ~92-93 s, traffic cars ~99-103 s — while
the phantom conductor runs all six as one ~98 s train. The pooled official median therefore sits
~1-2 s under the uniform phantom train depending on how many laps/which cars are sampled. This is a
start/placement + pack-cap effect, not a decision effect.

### Gate 5 — vanilla unchanged: **PASS**

Layer OFF, vanilla options (no `race.ai_difficulty`), same command minus `MOON_AI_DRIVE_NORMAL`,
`MOON_PHANTOM_CMP_TRACE=1`. The per-frame `cmp:` stream (old binary vs R11 binary), first N frames:

| frames | old md5 | new md5 | |
|---|---|---|---|
| 1000 | a226a12c… | a226a12c… | MATCH |
| 3000 | 0f6a8876… | 0f6a8876… | MATCH |
| 3500 | 27d5f038… | 27d5f038… | MATCH |

Identical frame stream with the layer off. (Tails differ only because each run was killed at a
different wall-clock frame count.)

## What would be needed to pass gate 4

The remaining gap is the phantom conductor's flat headway cap (`race_run.c:~3344`, 0.5 s / 8-45 m, any
line) plus the officials' head start (they grid ahead, some in permanent clean air). A line-aware
phantom cap (cap only a car ahead on the same/adjacent line, like the sight bridge `race_run.c:328`)
was tried: it flips the gap the other way — phantoms jumped to ~88.5 s vs officials ~100.75 s
(**−10 %**) — because the officials' own sight cap is not line-matched to it. A matched pair of caps
(and/or spreading the phantom grid) is the next dish; it is an execution/placement change, not a
decision/write-back change, so it is out of R11's step-1 scope.

## Not verified

- Captain's route (launcher → GT Mode → screen) and pixels — headless `--drive` (B-spec player) only.
- `race.ai_difficulty` was set in a throwaway `options.ini` (`medium`); the OPTIONS screen path was not
  driven.
- Longer/more-lap medians would tighten gate 4's number; 5-10 laps is what is measured here.
