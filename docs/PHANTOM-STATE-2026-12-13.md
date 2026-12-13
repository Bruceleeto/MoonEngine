# Phantom opponents: what is actually built (verified in the tree, 2026-12-13)

My earlier design docs described the October state and were wrong about the bridge. Read from the code:

## What already works

| capability | where | proof in code |
|---|---|---|
| Phantoms spawn and drive in their own conductor | `race_run.c` (`phantom_count`, `native_phantoms`, second conductor) | `phantom_count = field_size - d->cars` |
| **Officials see phantoms** | `gt4_phantom_sight()` (`race_run.c:243`) | writes the rival id `8+best` into `obj+0x51` and `obj+0x44 = 1.0`, nearest phantom within 80 m; `gt4_phantom_rival_speed()` answers the AI with the phantom's speed |
| **Phantoms collide** | `phantom_contact_pair()` / `phantom_contacts()` (`race_run.c:2709, 2811`) | official-vs-phantom and phantom-vs-phantom pairs, logged with positions |
| **Phantoms are classified** | `build_classification()` + `gt4_race_run_classification_order()` (`race_run.c:2156`) | ranks officials AND phantoms by laps/distance/finish; `class_frozen` when the player crosses |
| **A phantom that wins takes the win** | `main_session.inc:185-195`, `career_original.c:737` | championship points use `class_order` (phantoms occupy places and score nothing); `race_game_event_position()` returns `gt4_race_run_player_place()` whenever phantoms exist |

So the captain is right: the bridge exists. Officials react to them, contact is handled, and a phantom finishing ahead of the
player pushes the player down a place for prize and points.

## What is still missing (the real remaining work)

1. **Identity.** Phantoms are clones of official drivers, so two rows can share a name and colour. Research (same day)
   found spare disc identities: line 2 has 24 unused entries, line 3 has 30, line 6 has 24.
2. **The six-row display.** `display_position = position < 6 ? position : 5` (`main_session.inc`) clamps the *displayed*
   place, and the position table only holds 1..6. Scores are right; the screen lies.
3. **Championship rows.** Phantom championship points need a save-format change (six 16-byte rows at `context+0x30..0x8F`);
   today a phantom can take a place in a round but cannot hold a series row.

## The product position

Phantoms are the biggest requested feature and they stay. The scale is the differentiator: the count is limited by our own
arrays and the player's CPU, not by the game's structures - 50-100 phantoms is the target, against a bounded 12-32 for the
conductor-extension approach. The difficulty system then makes those phantoms drive like opponents instead of scenery.

---

## The fallback rule (captain, same day)

> "If we reach a hard ass wall again. We leave it as is and we just make sure the phantom opponents are 1:1 with
> officials. Thats our fallback. We cant keep bashing our heads while the other engines thrive ... if we dont step up
> our game one of them will gain traction and Moon Engine will never be played."

Read as policy:

- **A hard wall = leave it, do not siege it.** Report the wall with the measurement, mark it parked, move on.
- **The fallback product is phantoms at 1:1 with officials**, and it is enough to ship: same physics path, same AI
  model, same pace, same rules, same classification. Not a research project - a parity guarantee.
- **Never trade the fallback for a moonshot.** If a dish's only path is bashing a wall, the fallback wins.
- Track B already serves this: our own pedal controller was slower than the game's (median +3.2 s at 0.5, +5.7 s at
  1.0), so phantoms running GT4's own AI are, by construction, 1:1 with officials.
