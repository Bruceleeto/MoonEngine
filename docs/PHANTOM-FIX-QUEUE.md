# Phantom fixes — queue for the background run (2026-12-04)

Boss's call: this runs in the background; he is building the airship. **Nothing here launches the game.**
State file the driver must keep updated: `/mnt/ssd/moon-work/phantom-fixes-state.txt`
(`STATUS=RUNNING|DONE|BLOCKED`, `DISH=n`, `NOTE=…` — one `key=value` per line).

Order matters: cheap + measured first, so a broken dish cannot hold the rest hostage.

---

## Dish 1 — rubberband on phantom contact (measured cause)

`src/core/physics/race_run.c`, end of `phantom_contact_pair()` (~line 2417): after the impulse it
re-derives BOTH cars' course distance and writes it back:

```c
float dist = 0;
gt4_session(GT4_U32(ca + CAR_SESSION), 0x108, ca, 0, 0, 0, 0, &dist);
GT4_F32(ca + CAR_FIELD_COURSE_DISTANCE) = dist;
```

Session query `0x108` is a **different metric** — measured 717 m for a car the conductor had at
1708 m. Writing it back moves the car's progress, which is the rubberband Boss feels on contact.

**Fix:** delete both write-backs (keep the impulse and `contact_body_speed`). If some consumer
genuinely needs a refresh, use the measured constant origin offset — but default to deleting.
**Gate:** `cmake --build build-linux --target MoonEngine` exit 0, then a 60 s `--drive` run with
`MOON_PHANTOM_CONTACT_TRACE=1` must show contact lines **without** any resulting distance jump
(grep the trace: no `dist=` value wildly different from the pre-contact distance).

---

**RESULT 2026-12-04 (driver) — gate PASSED, premise REFUTED.** Write-backs deleted (commit 84cc607),
build exit 0, 100 s tsukuba `--drive` on a 12-car field logged **862 contacts** (651 with a real
impulse); `course_a`/`course_b` before->after differ by **0.000 m on all 1724 readings**. The 0x108
probe printed next to each contact returns the value already stored (median **0.0 m**, max **0.1 m**),
so this write-back was inert in the shipped build — it is not the rubberband the captain feels. Next
place to look when dish 1's symptom is picked up again: the mid-frame positional split itself
(`CAR_POSITION`, `REF_A/B`, `REF_A/B_PREV` moved after the guest already resolved the step).
Evidence log: `/mnt/ssd/moon-work/logs/dish1-contact-2026-12-04.err`.

## Dish 2 — phantoms are silent (measured)

A 12-car race logs `field_size=12 official=6 phantoms=6`, but `src/app/race_audio.c:348` sets
`a->cars = gt4_race_run_cars(run)` — the OFFICIAL six. The bank loop at `:454` and every voice
loop (`:688`, `:1005`, `:1015`) therefore never touch phantoms. They have no engine bank, no
voice → silent. Evidence: `race audio: car 0..5` only, on a 12-car field.

**Fix:** give the audio layer the phantom cars too — same recipe officials use:
`gt4_volume` entry → garage `+0x20` → ROW `0x38` `+0x18` soundNum → `gt4_engine_bank_open_car`
with the phantom's own specdb label, plus road noise and the racing-line variant. Keep the
official indices byte-identical (`cars[0..5]` must sound exactly as today); phantoms go after.
Start with engine + road layers only; backfire/tyres can follow.
**Gate:** same 12-car `--drive` run must print bank lines for **12** cars, and the six official
lines must be byte-identical to the run before the change.

---

**RESULT 2026-12-04 (driver) — dish 2 gate PASSED, verified by the driver's own A/B.**
Pre-change build (`216a766^` source) on a 12-car field printed **6** bank lines; HEAD printed **12**
(cars 0-11), and the six official lines are **byte-identical** between the two builds (`diff` clean),
stable across two runs. Build exit 0 for both. Phantom engine banks open with each phantom's own specdb
label and non-zero layers (e.g. car 8 `engine=54308 layers=5/3/5`). Logs: `/tmp/d2-pre12.out`,
`/tmp/d2-post12.out`, `/tmp/d2-post12.err`. **Not verified:** that a phantom is audibly distinct in a
live mix (only the bank-open path is proven), and phantom tyre/backfire layers are still unwired.

## Dish 3 — phantoms never overtake (they slow down when the player slows)

`src/core/physics/ai.c:1221-1240`: a phantom picks one rival (`0x51`) and **caps its target speed
to that rival's speed** with gap penalties. Nothing ever sets the want-to-pass accumulator
(`0x44`) or the side-clearance marks (`0x49..0x4C`), so the game's own `lane_change()`
(`ai.c:2447`) never leaves its "pass = 0" branches.

**Rule learned the hard way — do not pay for traffic twice.** Feeding the pass inputs AND keeping
the rival-speed cap measured 11.5% pace loss. Whichever way this dish goes, the two must be
mutually exclusive, decided from the same state the game reads, and the count of frames where
both are active must be zero.

**Approach:** synthesise `0x44` and `0x49..0x4C` from the merged classification (a car on the same
line, within a short gap, slower than us ⇒ want to pass), and skip the speed cap on the frames
where `lane_change()` can actually move. If pace breaks, **revert to the cap and report BLOCKED**
with the measured numbers — a phantom that is slow but steady beats one that is fast and wrong.

**Gate:** `tools/pace_check.py` (same-car 1:1 within 1% average / 15% spread) AND switch-rate
parity within ±25% of the officials, AND no pace regression, AND the rubberband dish's contact
trace clean afterwards.

---

**RESULT 2026-12-04 (driver) — dish 3 BLOCKED, behaviour unchanged and re-verified.**
Measured 12-car tsukuba baseline (702 samples per kind): officials 124 lane switches, phantoms 147
(+18.5%). A phantom's `w44`/`s49..4c` come from other phantoms in its own conductor; its only
official-facing input is the bridge cap. One change was tried (release the cap while `obj+0x18 > 0`,
the hold `lane_change()` reads): cap+lane overlap 13 -> 0 and switches 148 vs 124 (+19.4%, inside
+-25%), but three phantoms lost 12-15% pace (18.11/18.06/17.26 -> 15.27/15.99/15.77 m/s). Reverted to
the cap. Only the env-gated measurement harness is committed (`b8ffd59`, read-only, no behaviour line
touched). Driver re-ran `phantom_verify.sh tsukuba 3 s500_63` after the revert: **RESULT: ALL GATES
PASS** (same-car pairs compared: 0, so G1b was not exercised). Wall: an official rival exists only in
the merged order, never in the phantom conductor, so `lane_change()` cannot close a merged gap and the
cap is re-applied every frame. Logs `/tmp/sanji-dish3.out`, `/tmp/driver-verify-d3.out`.

## Dish 4 — GT Mode ESC replays the intro

`src/app/main.c:4969`: `show_opening = intro_override == 1 || menu_option_number(NULL,
"opening_after_autoload", 1) != 0;` — returning from GT Mode to the front end is treated like a
cold start, so the opening movie plays again.

**Fix:** one "already played this session" flag that suppresses the opening after the first
playback (respect `--intro` when explicitly asked).
**Gate:** build + a scripted run that opens GT Mode, exits to the front end, and shows the opening
did NOT replay; the very first boot of the same session still plays it.

**DONE 2026-12-05 — commit `848d046` "gtmode: exiting GT Mode returns to the front end, not the
opening again" (src/app/main_support.inc, +4 lines). In main, shipped in v0.5.2. Not re-tested by
the captain on his own route; the gate above is what still needs eyes.**

---

## Final step — Windows build, DO NOT LAUNCH

```
cmake -S . -B /mnt/ssd/moon-win/build-phantom \
  -DCMAKE_TOOLCHAIN_FILE=/mnt/ssd/mingw-sdl2/toolchain-mingw64.cmake \
  -DMOON_DEV_BUILD=OFF -DMOON_VERSION=0.1.0 -DPython3_EXECUTABLE=/usr/bin/python3
cmake --build /mnt/ssd/moon-win/build-phantom --target moonengine -j3
```

Copy the exe next to `TEST-README.md` in that folder, update the README with what changed, and
set `STATUS=DONE`. **Never launch it** — Boss tests on Baki, tomorrow.

## Hard rules

- One dish per turn; one variable per turn. Never bundle two fixes in one change.
- Every claim needs a measured log line, not an opinion. A failed gate is a result: report it and stop.
- Never launch the game on Cortex. Never push to Jonhline's repo.
- If a dish stalls twice, mark `STATUS=BLOCKED` with the measurement and move to the next dish.
