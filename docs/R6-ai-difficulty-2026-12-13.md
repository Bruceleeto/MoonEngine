# R6 — `race.ai_difficulty` wired to the race (measured 2026-12-13)

The key was already read by `video_settings.c`; the picker had been retired so the race always got
`0`. R6 finishes the wire: the OPTIONS row is back in **Tweaks** beside Phantom Opponents / Field
Size, `video_settings_ai_difficulty()` returns the loaded value, and that value now reaches
`gt4_race_run_set_ai_difficulty()`. Vanilla stays a zero-write no-op.

## What changed

- `src/app/video_settings.c`: new `VS_AI_DIFFICULTY` row (label **AI Difficulty**,
  `Vanilla|Easy|Medium|Hard|Ruthless`) in the Tweaks group after Field Size; get/set/read-draft/
  choices-from-options/enter wiring; static-row choice indices shifted `57/58/59 → 58/59/60` to make
  room; `video_settings_ai_difficulty()` returns the stored value instead of `0`.
- `src/app/main.c`: removed the studio-page skip of the "AI Difficulty" row, so both settings pages
  show it and the parity gate still passes.

The ladder itself is unchanged (prior recipes). It writes only AI profile **inputs** —
`race_run.c:1517` offsets `{0x6c throttle ceiling, 0x00 brake trim, 0x60 steer rate, 0x0c steer
gain, 0x04 corner speed}` scaled by `ai_diff_mul` (`race_run.c:1518`). No car physics (mass, engine,
tyre) is touched, so the R6 STOP rule does not fire.

## Gate

### 1. The value reaches the race, officials AND phantoms

Normal race (`--drive`, tsukuba, `s500_63`, `race.phantoms=1`, `race.field_size=12`). Each non-vanilla
mode logs 11 writes with one mode: `ai diff: car=1..5 mode=X` (officials) **and**
`ai diff: car=6..11 mode=X` (phantoms). Vanilla logs **0** `ai diff:` lines. Example (hard):

```
ai diff: car=1 mode=HARD ... ai diff: car=5 mode=HARD
ai diff: car=6 mode=HARD ... ai diff: car=11 mode=HARD
```

Settings-parity gate (`MOON_SETTINGS_PARITY=1`): both pages list
`row=16 AI Difficulty default=Vanilla current=Vanilla` (open) and `row=7 ...` (closed); no drift.

### 2. Vanilla reproduces today's 6-car frame hash, bit for bit

Pre-change binary (built from HEAD before these edits) vs the new binary; vanilla; same course, same
car, same window. The six officials' **`pos table` physics-frame stream** (the deterministic per-frame
state trace) is byte-identical:

| window | pre-change sha256 | new sha256 |
|---|---|---|
| officials id 0..5, f ≤ 12000 | `f177f3af84ebcdb4…` | `f177f3af84ebcdb4…` |
| officials id 0..5, f ≤ 33000 | `586e19542eefd7bb…` | `586e19542eefd7bb…` |

Run-to-run the full `pos table` stream is also identical (`a14501ae4022df26…`, two runs), so the
hash is a real fingerprint, not a one-off. Vanilla writes nothing (`ai_diff_apply` returns at
`race_run.c:1632`), which is exactly why the stream cannot move.

### 3. Every mode, 3 runs, normal 6+1 field

`race.phantoms=1`, `race.field_size=7` (6 officials + 1 phantom), tsukuba, `s500_63`,
`MOON_RACE_LAPS=5`, `MOON_RACE_SPEED=12`, `MOON_PHANTOM_POS_TRACE=1`. Lap times from the
deterministic `total` crossing of each `len`, laps 2+ (lap 1 is the rolling start). 3 runs each:

| mode | official lap median (s), runs 1/2/3 | phantom lap median (s) | phantom contacts / lap | product decisions | probe decisions* |
|---|---|---|---|---|---|
| vanilla | 92.06 / 92.06 / 92.06 | 100.70 | 0 | 0 (void) | 0 (void) |
| easy | 97.50 / 97.62 / 97.62 | 104.93 | 0 | 0 (void) | 2167 |
| medium | 94.39 / 94.39 / 94.48 | 101.69 | 0 | 0 (void) | 1450 |
| hard | 91.79 / 91.79 / 91.79 | 100.12 | 0 | 0 (void) | 989 |
| ruthless | 96.68 / 97.02 / 96.68 | 102.84 | 0 | 0 (void) | 1279 |

\* `MOON_AI_DRIVE_NORMAL=1` is the **lab probe**, not the product: the shipped craft layer is
lab-only (`ai_race_craft.c`, "normal race gate returns"), so on the captain's route every mode
produced **0 decisions** — all five are void cells for decisions. The probe shows the mode is at
least wired into the decision layer (ruthless also fires DEFEND_ON/OFF, 571 each).

Phantom and official pace move in the **same order** per mode (hard fastest, easy slowest, for both),
so the phantom beside an official is not driven to a different scale.

## The ladder is not monotonic — reported, not hidden

Ordered fastest→slowest: **hard 91.79 < vanilla 92.06 < medium 94.39 < ruthless 96.68 < easy 97.50**.
`hard` and `easy` bracket vanilla as expected, but **`ruthless` is ~5 s/lap slower than `hard`**
(brake trim ×1.35, steer rate ×1.22, corner speed ×1.15 make it over-brake / over-commit in traffic),
and `medium` is slower than vanilla. That is a design consequence of the existing profile
multipliers, not of the R6 wiring. Per the recipe, I am reporting the measurement and leaving the
multiplier table to the captain rather than retuning it here.

## What was not verified

- Official–official contacts are not instrumented in a normal race, so "contacts per lap" is only
  measured for phantoms (`phantom contact:`), which was 0 everywhere. No official contact counter.
- The 3-run official medians for easy/medium/ruthless vary by ~0.1 s because the timed-out runs end
  on different laps; vanilla and hard are exactly reproducible.
- The UI screenshot of the OPTIONS row was not captured; presence is proven by the parity gate.
- Lap medians are from the 6+1 field for a clean read; the captain's 12-car default is traffic-
  dominated (officials stuck behind the slower phantom cars) and does not isolate the mode.
