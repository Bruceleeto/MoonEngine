# R5 GATE ZERO — phantom pace vs officials (measured 2026-12-13)

Source of the gate: `docs/DISH-2026-12-13.md`, R5:

> GATE ZERO before any picker: (a) officials see phantoms as racers; (b) a phantom's lap pace is
> within noise of an official's over 5 laps on a normal race. If either fails, report and STOP — a
> picker on unequal cars is a lie.

**Verdict: (a) PASS, (b) FAIL. The `race.ai_difficulty` picker is withheld.** A difficulty picker
over officials and phantoms cannot be honest while a phantom in the *identical car* laps ~8–10 %
slower than the official.

## How it was measured

Normal race (no `--ai-lab`), `race.phantoms=1`, `race.field_size=12` (6 officials + 6 phantoms),
Tsukuba, player/official/forced phantom all in the same car. Five laps via `MOON_RACE_LAPS=5`.
One phantom is forced into the officials' model with `MOON_PHANTOM_CAR=s500_63` (the test-only hook
in `race_game.c` that "puts [a phantom] in the same model as an official"); it then clones official
slot 5's entry, params and line (`race_run.c` phantom build, `src = official with matching car`).
Officials and phantoms read the same course tyre type (`race_run.c:566` vs `:1295`, both
`db.row(0x22, SETTINGS+0xa0)[0x10]`), so the comparison is car-for-car equal.

```bash
D=$(cat /tmp/r5gate.path)          # throwaway XDG with the real options.ini copied in
DISPLAY=:95 XDG_DATA_HOME="$D" SDL_AUDIODRIVER=dummy \
  MOON_RACE_LAPS=5 MOON_PHANTOM_CAR=s500_63 \
  MOON_PHANTOM_POS_TRACE=1 MOON_PHANTOM_SEE=1 \
  ./build-linux/MoonEngine "/mnt/ssd/gt4/gt4.iso" \
  --drive --race-course tsukuba --race-car s500_63 --window 1280x720
python3 tools/pace_check.py /tmp/r5-gate.log --window 600 18000
```

Logs (raw `pos table:` / `see:` traces) kept at
`/mnt/ssd/moon-work/r5-gate-20261213T100640Z/` (`r5-gate.log` 5 laps, `r5-gate2.log` 3-lap repeat).

## Gate (a) — officials see phantoms: PASS

`MOON_PHANTOM_SEE=1` → `gt4_phantom_sight()` injects the nearest phantom ahead into each official's
own `obj+0x51/0x44` follow target. Officials 0–3 logged 182 `see: ... kind=phantom` samples over the
5-lap run (129 in the repeat). Officials drive *toward* phantoms; sight is on in a normal race.

## Gate (b) — phantom lap pace within noise: FAIL

Lap times between successive start/finish crossings (frames / 60), deterministic across the two runs:

| car | lap 2 | lap 3 | lap 4 | lap 5 | mean |
|---|---|---|---|---|---|
| official `s500_63` (id 5) | 95.5 s | 91.0 s | 90.0 s | 92.5 s | 92.25 s |
| phantom `s500_63` (id 6)  | 104.0 s | 96.5 s | 99.5 s | — | 100.0 s |

Phantom is **+7.75 s/lap (≈8.4 %)** slower in the same car. Independent `pace_check.py` same-car
gate: phantom avg **20.58 m/s** vs official **23.01 m/s = 10.58 % apart** (limit 1 %).

Repeat (3 laps, `r5-gate2.log`): official 95.5 / 91.0 / 90.0 s, phantom 104.0 / 96.5 s;
`pace_check.py` same-car **21.05 vs 22.80 m/s = 7.65 % apart**. The deficit reproduces exactly.

For scale, vanilla lap-time noise is ~0.2–0.5 s (the same sim reproduces these laps to the
frame). A 5.5–9.5 s/lap gap is not noise.

## Why this stops R5

The gate forbids shipping a picker on unequal cars. The pace deficit is the **phantom AI/step, not
car setup**: same model id, same entry clone, same course tyre type — only the conductor differs. An
`easy/medium/hard/ruthless` ladder applied to "(official pace) vs (already ~9 % slower phantom)" would
be two different scales wearing one name.

Next work is phantom pace parity (a separate recipe), not the picker. Re-measure this gate before any
picker is built.

## Not verified

- The captain's own route (launcher → GT Mode → race) and pixels — this is the headless `--drive`
  race, the game's real sim, not his screen.
- A rated (non-forced) phantom paired by model; only the forced same-car pair proves gate (b).
- Field sizes other than 12.
