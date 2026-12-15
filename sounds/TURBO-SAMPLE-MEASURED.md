# The flutter sample — measured (youtu.be/D3djVW3dSGA, 27.1 s, mp3→48 kHz mono)

What the real "sututut" is, measured instead of guessed:

| quantity | measured |
|---|---|
| modulation rate | **22 / 27 / 32 Hz** in different spots (one fast patch at 65 Hz) — not 12-16 Hz |
| chuff spacing | 30–45 ms, ~15 ms at the fast patch |
| spectrum, 100–600 Hz | **55–72 %** of the energy (the body / vowel) |
| spectrum, 600–2 000 Hz | 7–11 % |
| spectrum, 2 000–6 000 Hz | 15–32 % (the hiss on top) |
| spectral centroid | ~1 850 Hz |
| envelope | sharp dip between chuffs (air completely stops), then near-flat top (~0.4 of peak) — not a spike-and-decay |

## What that means for the synth

1. **Vowel is LOW.** The flutter body sits at ~100–600 Hz, not at the 1.4–4 kHz of my earlier tries.
   Stage 1's formant (1.5 kHz for the suction) is too high for the flutter — the flutter needs its own
   lower vowel (roughly formant × 0.3) with the 2–6 kHz airy band layered at about −6 dB.
2. **Rate is 20–32 Hz** (fast patch 65 Hz), with a **real gap** between chuffs (duty ~50–60 %).
3. **Envelope is a gate, not a thud**: flat-ish top, quick drop, short silence — no long exponential tail.

## Calibration targets

- rate: 22 + 8·(boost/bmax) Hz (stage 1 → ~30)
- chuff vowel: 100–600 Hz band (Q low), plus 2–6 kHz band at −6 dB
- gate: rise 3 ms, flat 60 % of the period, fall 5 ms, then zero — no tail
