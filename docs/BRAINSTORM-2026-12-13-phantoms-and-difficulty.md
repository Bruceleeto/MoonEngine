# Brainstorm brief — phantom opponents + a difficulty system (for 2026-12-13)

Captain's words: *"Regarding phantom opponents. Very important to me. Difficulty system too. Huge brainstorming
tomorrow. And a ton of research to pull this. Very important."*

This file is the spine for that session. Every claim below is either measured in this repo or marked UNKNOWN.

---

## 1. What already exists (measured)

| thing | state | where |
|---|---|---|
| Phantoms spawn | yes — second conductor at `0x01D10000`, CAR_COUNT=6 officials unchanged | `race_run.c`, branch `experimental/more-than-6` |
| Phantoms race | they drive, but they are **statically spawned** on a rolling start — they look parked while officials drive off | `docs/PHANTOM-NEXT-SESSION-PROMPT.md` |
| Phantom identity | **clones of official drivers** (duplicate labels) — points/prize would merge into the official's row | phantom spec, 2026-10-26 |
| Classification | finish/prize/points read **only the official six** (`race_game_finish_order` ranks 6) — a phantom that wins is invisible and the player is still credited 1st | measured |
| Save depth | career points arrays are **six deep** (`career_race.points[6]`, `q.total_points[6]`) | measured |
| Position table | official `+0x5B3` places are only 1..6 — an 8-car race can never display 7th/8th | measured |
| Widening the conductor | ~218 sites (`MEASURED-TAIL-SITES.md`) — a guest rewrite, rejected as the approach | measured |

**The design that survived scrutiny:** keep the guest conductor at six. Add ONE native merged classification
layer over officials + phantoms that covers live position, finish order, results board, prize and points.
Phantoms need unique identities sourced from the opponent pool (name + colour), not clones.

## 2. The difficulty system — what "difficulty" can honestly mean

Four families of lever, and they differ enormously in cost and in how the player experiences them:

1. **Pace** — how fast the AI actually drives: throttle/brake points, cornering speed, top-speed use.
   Cheapest to fake (a multiplier), hardest to make feel honest (a multiplier feels like rubber).
2. **Behaviour** — do they defend, do they yield, do they make mistakes, do they punt you off.
   This is what separates "hard" from "cheating"; it lives in the AI, so it needs the AI understood.
3. **Rubberband** — the series' own trick: pace scales with the player's distance. GT4 already does some of
   this (UNKNOWN how much and where).
4. **Fields** — car choice, grid position, tyre wear, fuel, race length, number of opponents (phantoms are
   literally this lever: more cars, more pressure).

**Question for the captain, to settle before any code:** is difficulty allowed to be adaptive (a fair fight
that stays close) or must it be honest (a fixed faster car that can genuinely run away from you)? The answer
decides whether we touch the rubberband at all, and whether we should name the levels by intent
(e.g. "Club / National / Pro / Alien") rather than by a multiplier.

## 3. Research to pull before the brainstorm (ordered, each ends in a file)

1. **Where GT4's AI actually lives.** The decomp says the race is the one part that is NOT scripted — so AI is
   native code. `gustavocanepa/gt4-decomp` has `knowledge/architecture.md` (race subsystem), `classes.json`
   (509 RTTI classes) and a coverage map. FIND: the AI class, its per-frame entry, and what state it reads.
2. **What data drives opponent skill.** SpecDB holds car specs; per-driver/opponent entries, course-specific
   AI hints and any "skill" fields are UNKNOWN. Nenkai's GT Modding Hub + GTSpecDB (open source) are the tools.
   FIND: the exact fields, then a sample: does an official opponent's skill differ per race?
3. **Does GT4 rubberband, and by how much?** MEASURE, don't read about it: instrument official car speed vs
   player distance in a long race, plot it. `MOON_PHANTOM_POS_TRACE` and the physics telemetry already exist.
4. **How our phantoms differ from officials today.** We know they spawn statically. FIND: whether calling the
   guest's own start routine (`session.c:1031`, method `0xF0`) makes them roll, as the existing note proposes.
5. **Identity plumbing.** How the game builds a driver's name/colour/number, and whether the opponent pool is
   larger than six (i.e. is there a 7th and 8th identity already on the disc we can borrow).
6. **Save extension.** Whether points arrays can be widened compatibly or whether phantom championships stay
   outside the career save (documented limit) — the cheap answer first.
7. **Precedent.** How Spec II's Event Synthesizer exposes difficulty (it does — the mod added it), and what
   levers other PS2-era racing games gave players. What the captain already likes in GT4's own structure.

## 4. What must NOT happen

- No resolution/render-scale shortcuts in the name of "smooth AI" (standing law).
- Nothing shipped on by default; the authentic game stays the reference (LAW 12).
- No per-consumer patches to the classification. ONE merged layer, or it rots.
- No widening the guest conductor to 7+ (218 sites, already rejected with evidence).

## 5. The Lab rule still applies

Anything built to test AI behaviour lives behind the Lab (test registry in `docs/LAB.md`), and "it works in the
lab" is never proof for the captain's route. Evidence is a real race, on his machine, with a screenshot.

---

## 0. The captain's decisions (2026-12-12 night, verbatim intent)

| # | his answer |
|---|---|
| 1 | **Speed comes from smoothness** — compute the fastest, smoothest corner line, and compute it better |
| 2 | **No rubber-banding.** He believes it was a bug, so gap-based speed cheating is out |
| 3 | **Mistakes are the difficulty** — oversteer, over-braking, a window to gap them, never obvious |
| 4 | **Relentless defends and is still the fastest**; it only defends once you are actually there |
| 5 | **Officials too**, not just phantoms |

Consequence: the four modes stay (`easy/medium/hard/ruthless`), but the ladder has to become a **behaviour +
mistake-rate** scale that also produces real pace at the top, and it must run in normal races (today the craft
layer is lab-only, `ai_race_craft.c:152`).

Research running tonight: Experiment 1 (which profile fields move lap time), then the speed-profile tool
(`tools/ai_speed_profile.py`, self-tested) against the real authored line.
