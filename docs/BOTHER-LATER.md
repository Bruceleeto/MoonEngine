# BOTHER-LATER — parked, not forgotten (created 2026-12-07)

Boss's parking lot. Nothing here is fired. Each line says WHY it waits and WHERE the research lives.

## 1. The AI difficulty system (parked by the captain, 2026-12-07)
Status: **retired for now.** One locked mode; the OPTIONS → Tweaks difficulty row is removed. What ships instead:
officials can SEE phantoms (always on, vanilla included). The four-mode ladder, feature masks and pace levers stay in
the code but are unreachable from the UI.
Resume when: Boss asks for difficulty again. Then the ladder must be **behaviour, not speed** (easy = awareness,
medium = overtake, hard = plan+abort, ruthless = +defend/80 m), and every mode needs a real race table.
Evidence: `docs/AI-SYSTEM-COMPARE.md`, `/mnt/ssd/moon-work/AI-DIFFICULTY-STATE.md`.

## 2. Android + MediaTek — the A34's 5 fps
Hardware: Samsung A34 = **MediaTek Helio G85 / Mali-G52 MC2**. Not a Qualcomm device; Adreno tuning does not apply.
Research done, dish NOT fired: `docs/vulcan4/RESEARCH-MALI-A34-PERF.md` (11.8 KB, measured: every render pass uses
`loadOp=LOAD` + `storeOp=STORE` on a 19.6 MB colour+depth pair; depth is not transient; Vulkan 1.0 only, so
`VK_STORE_OP_NONE` is unavailable). Recipe parked: `~/.hermes/recipes/moon-mali-loadstore.txt`.
Resume when: Boss wants Android perf. Step 0 is measuring begins-per-frame (the scene target can begin twice a frame).

## 3. Android touch input (A34, no controller)
The launcher polls raw mouse events; Android synthesis of touch→mouse is disabled, so a finger does nothing on the
launcher. Odin 2's pad works fine. Recipe parked: `~/.hermes/recipes/moon-android-launcher-touch.txt`.

## 4. Old DISPATCH-QUEUE items — statuses are stale, must be swept before promising anything
From 2026-10-19/24: settings' green EXIT landing on the wrong screen; buttons sometimes not registering; two presses
to select; touch-friendly settings; exit button on splash/cutscene; A34 results after "clear data".
Already shipped since (so do not re-report them): skip intro/splash, window geometry remembered, render/scene scale knobs.

## 5. Phantoms — dish 3 blocked
Lane-overlap on phantom contact fixed (13 → 0 overlapping pairs) but cost 12–15 % pace, so it was reverted.
Next attempt needs a pace-neutral overlap rule. Evidence: `/mnt/ssd/moon-work/phantom-fixes-state.txt`.

## 6. Trace harness — brick 2
`--seek N` frame-exact replay (record a race, step to a frame, re-trace). Plan written:
`/mnt/ssd/moon-work/TRACE-HARNESS-PLAN.md`. Brick 1 (JSONL event log + `tools/moon_trace.py`) is landed.

## 7. Craft room gate is inert
`why=room` never fires (0 in every run), so HARD's abort feature is dead code. Needs a real clearance metric
(time-to-contact, not lateral distance) before it can be tuned.

## 8. Release / push
5 commits sit on local `main` ahead of `origin/main`. No push, no version bump — by Boss's rule releases are
numbered by him and go to every platform at once.
