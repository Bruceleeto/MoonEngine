# Difficulty design — the 4.5 s budget (decided with the captain, 2026-12-13)

## The decision

Difficulty is a **budget of real pace**, not a pile of feature flags. Measured last night: at its own
apexes the AI uses mu ≈ 1.00 of the 1.29 it is given (78 % of grip), and a minimum-time profile on the same
line predicts 59.7 s against the 64.3 s it drives. The bank is **≈4.5 s a lap**.

| mode | share of the 4.5 s | mistakes |
|---|---|---|
| vanilla | 0 % (disc AI untouched) | — |
| easy | 20 % | most, and biggest |
| medium | 45 % | fewer |
| hard | 75 % | few, small |
| ruthless | 100 % | none |

Captain's fork, answered: **build both and race them.** Track A guides GT4's own model with a better target;
track B takes the wheel and writes throttle/brake/steer from our own computation. Same metric, same field, side
by side - whichever wins on lap time without losing stability is the one the ladder is built on.

## Where the guidance lands (measured in the code)

`section_speed()` (`ai.c:2632`) derives the target from tyres, grip balance and the section's radius - it is
not a stored number we can simply edit. But its **output** is one variable:

    OF(0x28) = section_speed(obj, s);        /* ai.c:2752, also 2140, 2750, 2779 */

and `OF(0x28)` is what the AI's own corner/brake/throttle model then drives to (`ai.c:408, 1571-1588, 1847`).
So guidance = write a better `OF(0x28)`, and the physics, braking and throttle ratio all stay GT4's own.

## The rule for the write

For each section, with `v_game` = what `section_speed()` returned and `v_plan` = the minimum-time profile at
that section's distance:

    v_target = v_game + share * max(0, v_plan - v_game)

`share` is the mode's fraction (0.20 / 0.45 / 0.75 / 1.00). Nothing is ever slowed below the disc's own target,
so easy cannot make the AI slower than vanilla by accident - it simply gives less of the gain away.

## Why not the profile fields

Experiment 1 (22 cells, one field each): every profile field is equal or slower than stock; `prof+0x04` is the
one that moves lap time and it loses in both directions. The disc's tuning is already optimal for that car.
The target is the only knob with headroom, because the headroom is in the corners it does not take at the limit.

## Mistakes (second layer, after pace works)

Deliberate slow-downs only - a lift to 90 % for ~1 s on a straight, a short shift. Never profile nudges: at the
hairpin those cost nothing measurable and put the car on the grass 4-5 times out of 5. Cost must be measured on
**an AI car**, not the hero autopilot.

## Proof required before this ships

1. A probe (`MOON_AI_PACE_FRAC=<0..1>`) that applies the rule above, default off.
2. Lap times on the 6-car one-make at Tsukuba for share = 0 / 0.20 / 0.45 / 0.75 / 1.00, three runs each,
   medians reported. The ladder must be **monotonic** - if 0.45 is not clearly faster than 0.20, the design is
   wrong and we stop.
3. Same for Nürburgring, because a rule that is right on one course and wrong on another is still wrong.
4. The captain's own route, with pixels, before anyone calls it shipped.
