# R4 — Phantom start types (measured 2026-12-13)

Recipe: measure a rolling-start course and a standing-start course with `MOON_PHANTOM_POS_TRACE=1`, report every
phantom's and every official's speed at t=0 and t+2 s, distance travelled and AI throttle. Fix a wrong start type by
letting the game's own `race_start_at` run per phantom instead of hand-placing.

## Result — both start types are already correct, no start-type fix was needed

The phantom conductor is initialised with the guest's own start routine for every phantom. There is no live
hand-placement left; the only remaining copy was the dead `place_phantoms()`, now removed.

The guest path, file:line:

- `race_run.c:727` — `gt4_race_init_extra_car(PHANTOM_COND, PHANTOM_RACE, i, entry, car, ...)` per phantom.
- `init.c:1212` → `init_car` (`init.c:1152`) → `init.c:1181` — `session_call5(cond, 0xf0, i, ...)`, i.e. session
  method `0xF0`.
- `session.c:1191` → `race_start_at` (`session.c:1043`, the recipe's `session.c:1031` before line drift).

Start-type discrimination (`make_phantoms`, `race_run.c:471`) is `CONDUCTOR_FIELD_CLOCK_STOPPED_U != 0`; it agreed
with `START_SPEED > 0` on all eight courses swept today (tsukuba, nurburgring, laguna, motegi, autumn = rolling;
suzuka, highspeedring, grandvalley_east = standing).

| course | `rolling=` | `start_speed` | `start_distance` |
|---|---|---|---|
| tsukuba | 1 | 80 | -400 |
| nurburgring | 1 | 60 | -500 |
| laguna | 1 | 60 | -400 |
| motegi | 1 | 70 | -400 |
| autumn | 1 | 80 | -400 |
| suzuka | 0 | 0 | 0 |
| highspeedring | 0 | 0 | 0 |
| grandvalley_east | 0 | 0 | 0 |

## Rolling start — tsukuba, 12-car field (`--drive --race-course tsukuba --race-car s500_63`)

`race start: rolling=1 start_speed=80 start_distance=-400`
`phantom start: i=0 slot=6 kind=2 dist=-420 speed=80` … `i=5 slot=11 kind=2 dist=-520 speed=80` — the guest's own
`0xF0` result. Phantoms are already at `START_SPEED` (80 km/h = 22.22 m/s) at frame 0 and moving.

Frame 0 (t=0):

| car | speed m/s | throttle | dist m |
|---|---|---|---|
| off0 | 22.21 | 1.00 | 1715.4 |
| off1 | 22.21 | 0.01 | 1815.0 |
| off2 | 22.21 | 0.01 | 1794.8 |
| off3 | 22.21 | 0.01 | 1774.1 |
| off4 | 22.21 | 0.01 | 1754.1 |
| off5 | 22.21 | 0.01 | 1734.7 |
| ph6 | 22.22 | 1.00 | 1695.3 |
| ph7 | 22.22 | 1.00 | 1675.2 |
| ph8 | 22.22 | 1.00 | 1655.1 |
| ph9 | 22.22 | 1.00 | 1635.0 |
| ph10 | 22.22 | 1.00 | 1614.9 |
| ph11 | 22.22 | 1.00 | 1594.8 |

Frame 120 (t=+2 s):

| car | speed m/s | throttle | dist m | travelled m |
|---|---|---|---|---|
| off0 | 22.30 | 1.00 | 1760.0 | 44.6 |
| off1 | 22.16 | 1.00 | 1866.2 | 51.2 |
| off2 | 22.11 | 1.00 | 1843.8 | 49.0 |
| off3 | 22.15 | 1.00 | 1821.8 | 47.7 |
| off4 | 22.19 | 1.00 | 1801.0 | 46.9 |
| off5 | 22.25 | 1.00 | 1780.2 | 45.5 |
| ph6 | 22.90 | 1.00 | 1740.3 | 45.0 |
| ph7 | 22.96 | 1.00 | 1720.3 | 45.1 |
| ph8 | 23.20 | 1.00 | 1700.5 | 45.4 |
| ph9 | 23.03 | 1.00 | 1680.1 | 45.1 |
| ph10 | 23.31 | 1.00 | 1660.3 | 45.4 |
| ph11 | 23.22 | 1.00 | 1640.1 | 45.3 |

The phantoms roll with the officials (same start speed, same ~45 m travelled), not parked. Not regressed.

## Standing start — grandvalley_east, 12-car field (`--drive --race-course grandvalley_east`)

`race start: rolling=0 start_speed=0 start_distance=0`. The grid holds until the countdown releases the field at
f≈640; both kinds launch together and continuously (no teleport).

Frame 0 and frame 120 (t=0 and t=+2 s inside the countdown):

| car | speed m/s (f0/f120) | throttle f0 | throttle f120 | dist m (f0 = f120) |
|---|---|---|---|---|
| off0 | 0.00 / 0.00 | 0.00 | 0.00 | 2959.2 |
| off1 | 0.00 / 0.00 | 0.07 | 0.00 | 2998.8 |
| off2 | 0.00 / 0.00 | 0.07 | 1.00 | 2991.5 |
| off3 | 0.00 / 0.00 | 0.07 | 1.00 | 2983.4 |
| off4 | 0.00 / 0.00 | 0.06 | 1.00 | 2975.2 |
| off5 | 0.00 / 0.00 | 0.06 | 0.00 | 2967.3 |
| ph6 | 0.00 / 0.00 | 0.07 | 1.00 | 2950.4 |
| ph7 | 0.00 / 0.00 | 0.07 | 1.00 | 2942.4 |
| ph8 | 0.00 / 0.00 | 0.07 | 0.74 | 2934.0 |
| ph9 | 0.00 / 0.00 | 0.06 | 1.00 | 2926.6 |
| ph10 | 0.00 / 0.00 | 0.06 | 1.00 | 2918.7 |
| ph11 | 0.00 / 0.00 | 0.06 | 1.00 | 2910.7 |

Distance travelled through t=+2 s is 0 for both kinds because the standing start is still counting down. On release
the phantoms move continuously with the officials, e.g. phantom 6 world x 14.91 (f=600) → 15.73 (f=660) → 18.52
(f=720), no snap. The pose, wheel and ground state come from `gt4_car_init` type 0 on the extended grid
(`race_run.c:695` prints `phantom grid table: slots=6 -> 12`), so the standing type is not regressed.

## The clock copy at `race_run.c:3944-3952`

Kept. It is not made unnecessary by anything here: it copies the officials' race and running clocks into the phantom
conductor every frame so the phantom AI runs on the same race clock. Both start types above already produce the
correct start through `0xF0`; the copy is orthogonal to placement and is still required (unset it with
`MOON_PHANTOM_NO_CLOCK_COPY=1` and the phantom conductor runs on its own clock).

## Files and what was not verified

- Removed the dead hand-placement `place_phantoms()` (`race_run.c`, no caller; the Nov-14 note left it for the next
  pass). It wrote `CAR_POSITION` after init; deleting it does not change behaviour because the guest's init pose is
  reused for the standing hold.
- Not verified: a live screenshot of the standing launch (the headless `--drive` trace is the evidence here), and
  any course outside the eight swept above.
