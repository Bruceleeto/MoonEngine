# Parts on top of GT4's samples — keeping every engine itself

Two questions from the captain: with our own layers added, how does each engine stay
unique? And how are turbo/supercharger sounds actually synthesised?

## 1. Where uniqueness lives

The identity of an engine is in the **recorded base**: its firing pattern (cylinder
count and layout), the harmonics the exhaust pipe lets through, the mechanical noise.
A layer we add is a **part**, not a voice: it colours the base, it must never carry the
car.

Rules that keep 20 cars sounding like 20 cars:

1. **Relative, never absolute.** Every added layer is derived from the base's own
   fundamental: `f0 = rpm / 60 × cylinders / 2`, harmonics `k·f0`, or a fixed multiple
   of `rpm`. No layer has a pitch of its own that ignores the engine.
2. **Stay under the base.** Added layers sit 10–18 dB below the engine layer at full
   effect; at idle they are near silent. If you can still recognise the layer with the
   base muted, it is too loud.
3. **Gain and pitch curves are per car.** GT4's bank already carries per-layer gain and
   pitch; our layers scale from those, so a 3-cylinder kei and an inline-6 keep their
   own ratios.
4. **Parts gate the layers, nothing else does.** MUFFLER, TURBINE and the engine row
   decide which layers exist (that is already how the disc works: `normal0..3`,
   `turbo0..3`).
5. **One shared pitch reference.** Every layer follows the same rpm→pitch curve, so
   crossfades stay in tune (the same reason a studio uses one pitch curve for all loops).

## 2. Turbo, synthesised

What is audible from a turbo:

- a **whine** — a narrow high-frequency band (roughly 1–12 kHz) whose centre follows
  turbine speed, i.e. it rises with rpm and with boost;
- **air rush** — broadband noise that grows with boost;
- **blow-off / dump valve** — a short, bright noise burst when the throttle closes;
- **wastegate flutter** — a fast amplitude wobble when the boost target is held.

Cheap recipe (no samples, ~30 lines of DSP):

```
boost  = throttle × load_factor(rpm)          // 0..1
spool  = one-pole lag(boost, 250..600 ms)     // turbo lag, NOT instant
fc     = 1500 + 9000 × spool × (rpm / redline) // Hz, rises with both
air    = noise → bandpass(fc, Q≈8) × spool
tone   = saw(fc) × 0.15 × spool               // the metallic part
turbo  = (air + tone) × 0.25                  // under the engine
BOV    = on throttle drop > 50% and spool > .5:
         noise burst, bandpass swept 6 kHz → 2 kHz over 120 ms, ×0.5
flutter= wobble(12 Hz) × spool when |boost - target| < 5%
```

## 3. Supercharger, synthesised

Mechanically driven, so:

- frequency is **locked to rpm** by a fixed belt/pulley ratio (no spool lag);
- the whine is audible even at idle and rises linearly with rpm;
- character is a tight, almost tonal whine plus a boost hiss, no blow-off.

```
fc  = rpm × ratio / 60          // ratio ≈ 6..12 depending on the blower
whine = saw(fc) × 0.2 + bandpass(noise, fc×2, Q≈12) × 0.15
level = 0.15 + 0.5 × throttle
```

## 4. Other part layers worth having

- **Intake** — bandpassed noise that opens with throttle (the "gulp").
- **Exhaust rasp** — harmonic exciter: rectify or soft-clip the base layer's band and
  add it back; a racing exhaust is mostly this plus less low-mid damping.
- **Overrun pops** — random one-shots gated by `throttle < 5%` and high rpm (already in
  the port: `gt4_car_backfire`).
- **Cams / NA stages** — shift the harmonic balance upward (shelf EQ on the base's
  harmonic band) and raise the redline; no new layer at all.

## 5. Why this keeps GT4 intact

The base path is untouched: the same banks, the same SPU-style voices, the same layer
map. Our layers are mixed after the base, scaled by the part rows the disc already
reads. Vanilla part values produce zero added level, so a stock car is bit-for-bit the
GT4 sound, and a tuned car differs only by what the parts ask for.
