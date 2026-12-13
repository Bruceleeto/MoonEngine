# AI feature inventory -> state -> dish (2026-12-13)

The inventory is `docs/AI-DIFFICULTY-FEATURES.md`. This table says what is actually built, what is not, and which dish
owns each gap. Status is from reading the code today, not from memory.

| row | feature | state | dish |
|---|---|---|---|
| P1 | one field-wide difficulty | built | - |
| P2 | officials never converted | built | - |
| P3 | phantom physics 1:1 | built (0.2%/0.8% measured) | - |
| P4 | phantom body rendered | **built** (`race_view_set_opponents(..., n + phantoms)`, phantom labels/colours, `phantom draw:` counter at `race_game.c:4842`) | - |
| P5 | phantom identity | NOT built (spares exist: 24/30/24 unused) | `dish_phantom_build` |
| P6 | phantoms on first lab launch | partial | phantom polish |
| P7 | phantom engine audio | built | - |
| A1 | look-ahead cone scaled with speed | NOT built | **AI dish 1** |
| A2 | rival prediction / time-to-collision | NOT built | **AI dish 1** |
| A3 | full grid awareness (officials + phantoms) | partial (sight + clearance) | **AI dish 1** |
| A4 | alongside check at the apex | NOT built | **AI dish 1** |
| A5 | slipstream awareness | NOT built | AI dish 3 |
| A6 | lapped-car handling | **built** (`GT4_AI_LET_LAPPED_BY`, `ai_decision.c:139`) | - |
| A7 | gap + clearance reading | built (`clear_l`, `clear_r`) | - |
| B1 | side chosen by clearance | built (`ai_race_craft.c:205`) | - |
| B2 | continuous lateral offset | NOT built (discrete lane switch) | AI dish 2 |
| B3 | commit before the braking zone | partial | AI dish 2 |
| B4 | abort when the gap is small | built (`gt4_ai_abort_pass`) | - |
| B5 | late braking into a gap | NOT built | AI dish 2 |
| C1 | single legal block, then hold | NOT built | AI dish 2 |
| C2 | inside-line cover | built (line switch on defence) | - |
| C3 | crowding without contact | NOT built | AI dish 3 |
| D1 | computed corner speed | built (`section_speed`, the game's own) | - |
| D2 | planned braking | NOT built - Track A proved the target is not the lever | **Track B** |
| D3 | the five profile fields | **proven inert** (22-cell sweep) | dead, do not revisit |
| D4 | trail braking / full-width exit | NOT built | **Track B** |
| D5 | no rubber-banding | built by construction | - |
| D6 | corner-mode drive tables | the game's own | - |
| E1 | aggression level | partial (mode-based) | ladder dish |
| E2 | mistake rate | NOT built (field nudges failed: no cost, off-track) | ladder dish |
| E3 | contact floor | partial (abort exists) | AI dish 2 |
| E4 | decision log | built (`craft.jsonl`) | - |
| E5 | per-car difficulty | built | - |

## The queue that follows

1. **Track B (running now)** - our pedals vs the game's. If ours wins, the ladder is a controller; if it loses, the
   ladder is mistakes only. Everything below depends on this answer.
2. **AI dish 1 - prediction and alongside** (A1, A2, A3, A4). The captain's own worry: fast cars hitting slow cars.
   Test: mixed field, count avoidable contacts per lap.
3. **AI dish 2 - clean racing** (B2, B3, B5, C1, C3, E3). One legal block, continuous offsets, commit before braking.
4. **AI dish 3 - texture** (A5, C3). Slipstream and crowding; small, last.
5. **Ladder dish** - the 20/45/75/100 budget, now as a controller setting plus a mistake rate (E2 as deliberate
   slow-downs, never field nudges).

Every dish in this queue names the `moon-engine-ai-lab` skill so the chef reads the lab's rules before touching the
code, and every one of them ends with a measurement on a real race, not a probe.
