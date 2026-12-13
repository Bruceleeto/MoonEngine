# Research questions for the phantom + difficulty work (2026-12-13)

Format the captain asked for: **each question lists several candidate solutions**, what each one costs and
risks, how we would prove it, and which one I currently lean to. Nothing here is decided — this is the menu
we argue over tomorrow.

---

## Q1. How does a phantom come to exist at all?

A phantom is a car with a session, a physics body and a driver, but no guest slot in the official conductor.
The conductor stays at six (218 sites to widen it — rejected with evidence).

**A. Second conductor cloned at spawn (current).** We already build a phantom conductor at `0x01D10000` and
run the guest's own simulation on it. *Pros:* game physics for free, real collisions, real tyres. *Cons:* the
guest never started them properly (static spawn), and every consumer of "the field" ignores them.
**B. Reuse the six official slots, hide the officials.** Spawn the phantom *into* an official slot and make the
official invisible/inert. *Pros:* zero new plumbing — classification, points, results all just work. *Cons:* we
lose a real opponent per phantom unless we hide things the game still counts.
**C. Native mini-sim.** Phantom = our own simplified physics (racing line + speed profile), drawn by the
engine, not simulated by the guest. *Pros:* total control, cheap, any number of cars, difficulty is a
parameter. *Cons:* collisions with the player are fake, so contact feel is wrong; it is a different game.
**D. Conductor widening, small.** Instead of all 218 sites, widen only the *classification* arrays and keep the
guest at six. *Pros:* one place to change. *Cons:* still guest code reading arrays sized for six — needs proof
it never over-reads.

**Lean:** A for physics + D for classification, with B as the emergency fallback if the guest refuses to start
phantoms correctly.

---

## Q2. Why are phantoms parked on a rolling start?

Known: they are hand-placed; the guest's own start routine (`session.c:1031`, method `0xF0`) is never called.

**A. Call the guest's start routine per phantom** (the existing note's plan). *Risk:* the routine may assume a
grid slot in the official table; needs a scratch pointer set per call.
**B. Copy the official's start state into the phantom** — read the state of official car *n* on frame 0 and
write the same fields into the phantom, shifted by its slot. *Pros:* no guest re-entry, cheap. *Cons:* we are
guessing which fields matter; static spawn says we guessed wrong already.
**C. Let the phantom start standing, then hand it a speed** for the first second. *Pros:* trivial. *Cons:* it
will not look like the game, which is the whole point.
**D. Diff the live state.** Capture an official's state struct every frame for 2 s at a rolling start, diff
against a phantom's, and fix the differences one by one. *Pros:* evidence, no theory. *Cons:* slow, but it
converges.

**Lean:** D first (it tells us the truth), then A informed by D.

---

## Q3. What does GT4's AI actually read to drive?

UNKNOWN, and everything about "difficulty" depends on it. The decomp says the race is native, not scripted.

**A. Read the decomp.** `gustavocanepa/gt4-decomp` has the race subsystem mapped, 509 RTTI classes, a coverage
map. Find the AI class and its per-frame entry. *Cost:* reading, no risk.
**B. Find it by behaviour.** Instrument every read of the car's speed/position within a race frame and look for
the block that changes with AI skill. *Cost:* heavy instrumentation, but definitive.
**C. Ask the data.** GTSpecDB (open source) can dump GT4's SpecDB to SQLite; if opponent skill lives in data,
the fields are visible there without touching code. *Cost:* low.
**D. Compare two races.** Same car, same track, two different opponents; capture AI outputs (throttle, brake,
steer) and see what differs. *Cost:* low, tells us the *shape* of the difference, not the mechanism.

**Lean:** A + C in parallel (cheap), then B to confirm.

---

## Q4. What should "difficulty" actually change?

**A. Pace multiplier** — the AI's speed target scales. *Feels:* artificial, but trivial to implement and
instantly tunable.
**B. Behaviour knobs** — brake later, defend the line, make fewer mistakes, react faster. *Feels:* honest, the
way players describe good AI. *Cost:* needs Q3 answered.
**C. Rubberband strength** — how hard the pack chases you. *Feels:* the GT signature; can be loved or hated.
*Cost:* needs to know if GT4 already does it and how much.
**D. Field composition** — faster cars, more of them (phantoms!), better grid slots. *Feels:* honest, and it is
already our lever.
**E. Player-side handicaps** — tyre wear, fuel, weight ballast, no assists. *Feels:* punishing, and often
reads as "unfair" instead of "hard".

**Lean:** D as the backbone (it is honest by construction), B as the quality layer once Q3 lands, C only after
Q5 is measured, A only as a debug knob.

---

## Q5. Does GT4 already rubberband, and how much?

**A. Measure it.** Log official car speed vs player distance over a long race; plot speed against gap. If the
curve is flat, no rubberband; if it rises as the player pulls away, there it is.
**B. Read the AI code for a distance term** (after Q3). *Pros:* exact. *Cons:* comes later.
**C. Feel it.** Run a race, deliberately drop 20 s behind, see if the pack slows. *Pros:* free. *Cons:* not
evidence.

**Lean:** A, it is one instrumented race and it settles the question.

---

## Q6. Where do phantom identities come from?

Today they are clones, so points and prize would merge into an official's row.

**A. Borrow from the disc's opponent pool** if it is larger than six (UNKNOWN — research task).
**B. Generate** names and colours ourselves, and store them in the save alongside the phantom's points.
**C. Re-use official identities but suffix them** ("T. Makinen II"). *Pros:* zero new data. *Cons:* ugly, and
still merges in the results table unless the merge key is the slot, not the name.

**Lean:** A if the pool exists, else B with the save extension Q7 forces anyway.

---

## Q7. How do phantom points survive the save?

The career arrays are six deep.

**A. Extend the arrays** in the save struct. *Risk:* the guest writes/reads them; a length change moves
everything after it.
**B. A side table** in our own save area, merged at read time. *Pros:* no guest change. *Cons:* every reader
must consult it — must be the ONE layer, not a patch per screen.
**C. Phantom championships only** (phantoms count in a race, not in a series). *Pros:* honest limit, cheap.
*Cons:* a phantom cannot win a title.

**Lean:** B, with C documented as the fallback.

---

## Q8. What is the smallest thing we can ship first?

**A. Phantoms that roll, still invisible to classification.** *Value:* they look right. *Risk:* none new.
**B. Phantoms that finish, classified in the race only** (not the series). *Value:* a phantom can beat you.
**C. Full parity** (race + series + prize). *Value:* the captain's spec. *Risk:* the whole save question.

**Lean:** A, then B, then C — each one is a demo he can drive.

---

## Questions for the captain (these decide the branches)

1. **Adaptive or honest difficulty?** Should a hard race stay close by design, or should a fast opponent be
   allowed to run away and lap you?
2. **Presets or a slider?** Named levels (Club / National / Pro / Alien) or a number you tune per race?
3. **Does a phantom need to win a championship**, or is beating you in a single race enough for v1?
4. **Contact**: must phantoms collide with you believably, or is "ghost that races" acceptable at first?
5. **Difficulty applies to officials too**, or only to phantoms (so the disc's own races stay untouched)?

---

# VERDICTS (after the overnight experiments, 2026-12-13)

| # | question | paths offered | verdict now |
|---|---|---|---|
| Q1 | how a phantom exists | A second conductor (current) · B reuse official slots · C native mini-sim · D widen classification only | **A + D**. Widening the guest conductor stays rejected (218 sites, measured). B kept as the emergency fallback. C rejected: a phantom that does not use the disc's physics is a different game. UNTESTED end-to-end. |
| Q2 | why phantoms are parked on a rolling start | A call the guest start routine · B copy an official's start state · C fake a speed · D diff live state | **D first, then A**. Evidence beats theory here, and last night proved how expensive a wrong guess is. Still OPEN - nobody has run the diff yet. |
| Q3 | what GT4's AI actually reads | A read the decomp · B find it by behaviour · C ask the data · D compare two races | **ANSWERED.** `section_speed()` derives the target from tyres, grip balance and section radius, writes it to `OF(0x28)`, and that variable is what the AI drives to. The 22-cell field sweep proved the profile fields cannot buy pace. So: the target is the lever. |
| Q4 | what difficulty changes | A pace multiplier · B behaviour knobs · C rubberband · D field composition · E player handicaps | **DECIDED by the captain:** a pace budget (20/45/75/100 % of the measured 4.5 s) plus mistakes. B is inert (measured). C is out - he calls rubber-banding a bug. D stays as the phantom lever. E refused. |
| Q5 | does GT4 rubberband already | A measure it · B read the code · C feel it | **OPEN, deprioritised.** Nothing depends on it any more: the ladder is a budget of real pace, so if the disc already rubberbands we simply do not add more. |
| Q6 | where phantom identities come from | A borrow from the disc's opponent pool · B generate and store · C suffix official identities | **OPEN - dish queued** (`/tmp/dish_phantom_id.txt`): count the opponent lists' entries and read where name/colour come from, file:line. A if the pool has spares, else B. C rejected: it still merges rows. |
| Q7 | how phantom points survive the save | A extend the six-deep arrays · B side table merged at read · C race-only phantoms | **DECIDED: B.** No array extension (the guest writes those arrays). C is the documented fallback if B stalls. Not built. |
| Q8 | smallest shippable step | A phantoms that roll · B classified in the race only · C full parity | **A → B → C, in that order.** And before any of it, Wall 1 (identity), because a clone cannot be classified honestly. |

## Where the two big lanes stand

**Better AI (pace).** Measured and designed: the disc's knobs are inert, the AI uses 78 % of its grip, and the
prize on its own line is ~4.5 s a lap. Track A (guide the target) is running now; track B (our own pedals) is
next, and the ladder is built from whichever wins. Everything else - mistakes, defence - waits on that number.

**Phantoms.** Design written (`docs/PHANTOM-DESIGN-2026-12-13.md`), dish queued for Wall 1. The hard facts:
phantoms are clones, classification ranks only the official six, the position table only holds 1..6, and the
career arrays are six deep. Each has a named fix; none of them is a conductor rewrite.
