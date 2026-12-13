# Phantoms — the classification design (2026-12-13)

Captain's spec, unchanged since 2026-10-26: **a phantom does everything a normal opponent does.** If it wins,
it takes the win — the player is classified 2nd, gets 2nd prize money and 2nd championship points.

Today a phantom can be faster than you and the game will still hand you 1st, because finish, prize and points
only ever look at the official six. Three walls stand between here and the spec, in the order they must fall.

## Wall 1 — identity (cheap, visible, must be first)

Phantoms are clones of official drivers, so even if they were classified, their points and prize would merge into
the official's row.

- **Research first:** is the disc's opponent pool bigger than six? `line 2/3/6` hold the opponent lists; if the
  pool has spare entries, a phantom borrows a real unused identity (name + colour + flag) with no new data.
- **Fallback:** generate an identity and store it beside the phantom's points in our save area.
- Proof: the phantom shows its own name and colour in the position table, and two phantoms in one race do not
  share a row.

## Wall 2 — one merged classification layer (the core)

`race_game_finish_order` ranks the official six and nothing else; `+0x5B3` places only hold 1..6.

- Build **one** function that ranks officials + phantoms together, by the same rule GT4 uses for officials
  (finish time when finished, else distance/remaining), and have every consumer read it: position table, HUD
  position, results board, prize, points.
- Do **not** patch each screen separately — that is the trap the phantom spec already warns about.
- Player's own position must be derived from the merged ranking, so a phantom ahead of you pushes you to 2nd.
- Proof, in this order: (a) a phantom finishing ahead of the player makes the HUD read 2nd; (b) the results
  board shows the phantom above the player; (c) prize money is the 2nd-place amount.

## Wall 3 — points and prize persistence

Career arrays are six deep (`career_race.points[6]`, `q.total_points[6]`).

- **Side table** in our own save area for phantom rows, merged at read time by the same layer from Wall 2.
- No array extension: the guest writes and reads those arrays, and a length change moves everything after it.
- Documented limit if we stop early: phantoms classify in a race but do not enter a championship.

## Order of work

1. Wall 1 (identity) — small, and it makes every later test legible.
2. Wall 2 (merged ranking) — the actual feature; without it the rest is decoration.
3. Wall 3 (points) — needs Wall 2 and the side table.

## What is deliberately NOT in this design

- Widening the guest conductor (218 sites, rejected with measurements).
- Making phantoms official in the guest's own tables — we rank them ourselves instead.
- Any change to vanilla: with phantoms off, every one of these functions must return exactly what it returns
  today. That is a gate, not a hope.
