# Engine & turbo sound recreation — sources (research round, 2026-12-15)

The captain will judge authenticity. Every claim below is a quote or a direct reading of the
linked source; nothing here is my invention.

## The projects (all synthesize, none samples)

| source | what it does | turbo/surge approach |
|---|---|---|
| **SpartanEngine** `source/car/CarEngineSoundSynthesis.cpp` (github.com/PanosK92/SpartanEngine) | C++ engine sound for a game engine | see quotes below — the most explicit implementation found |
| **rawcommit-dev/engine-sound-synth** (GitHub, WebAudio) | firing-order pulses, exhaust waveguide, turbo, BOV/flutter | bandpass 2.5 kHz Q1.3 + HP500, 45 %/12 % gate, 22→9 Hz, τ 0.25–0.55 s |
| **WattGrowl** (wattgrowl.com — synth app, RB26DETT "Stututu") | **purely synthesized** turbo sounds, no recordings | "Each stall is a short note. The notes fall in pitch as the wheel slows and come quicker as the pipe empties, from about 9 to 13 a second" |
| **YigitSalihEmecen/Engine_Sim** (GitHub, WebAudio) | "Bolt-on turbo. Spool whine, flow rush, blow-off valve and the compressor-surge **stu-stu-stu**" | procedural, no samples |
| **VinZu17/Engine-Sound-Simulator** (GitHub, TS) | "Turbo flutter — **\"Stututu\" sound on boost pressure release**" | oscillator synthesis + sample crossfade |
| **finicu212/REDLINE** (GitHub, Svelte) | "BeamNG-style exhaust energy model with spool lag, wastegate, compressor back-pressure, and blow-off valve" | physics model |
| **MacCracken/ghurni** (Rust, docs.rs) | mechanical synthesis: turbines, forced induction, blade-pass frequency | spool lag + BOV burst |
| **DasEtwas/enginesound** (Rust, GUI/CLI) | based on a paper: *Physically informed car engine sound synthesis for virtual and augmented environments* (ResearchGate 280086598) | intake/exhaust pipe/chamber simulation |
| **Bodzijun/SBP-Reaper-Scripts** `MotorSynth.jsfx` | Reaper JSFX | spool inertia curves, surge wobble `sin(phase*2π)*overpump_env`, BOV pink+white noise HP |
| **Leonxlnx/earshot** `dsp.py` | code-written sounds library | `air()` = aerodynamic spectrum with gusting + optional whistle |

## The mechanism, in the sources' own words

**SpartanEngine** (`CarEngineSoundSynthesis.cpp`) — the code:

- "// compressor surge, the trapped charge stalls the wheel in a train of chops that
  slows and falls in pitch as the wheel spins down, the stutututu after a shift"
- "// a surging wheel is being slammed by its own charge and slows down fast"
  → `shaft_target *= 1.0f - 0.55f * m_surge_env;`
- surge rate: `m_surge_rate = 24.0f + 10.0f * charge;` then `m_surge_rate += (11.0f - m_surge_rate) * m_surge_rate_slew;`
  → starts ~24–34 Hz, **slews toward 11 Hz** as the wheel slows.
- each chop: `m_surge_burst` reset to `0.7f + 0.3f * rand()` on phase wrap, multiplied by `m_surge_burst_decay`
  → each chop is a **short decaying burst**, random ±30 % level.
- the chirp's sound: `surge = (vent * 3.0f + sinf(m_whistle_phase) * 0.6f) * chop;`
  → **vent noise + the wheel's own tone** (whistle sine) gated by the chop. Not pure noise.
- flutter (wastegate float, at the boost limit): `m_flutter_phase += 27 Hz`, `1.0f - 0.45f * amt * (0.5+0.5*sin)`
  applied to the whistle gain — a 27 Hz amplitude wobble, not bursts.
- whistle frequency: `freq = 900.0f + 6500.0f * powf(shaft, 1.6f);` (2 sines + bandpass noise)
  `shaft` from boost: `0.08f + 0.92f * sqrtf(boost_norm)`.
- BOV: `m_bov_env = charge * (0.35 + 0.25*stage)` when `turbo_bypass_valve`; freq ~ `3200 + 800*stage`
  sweeping to 700 Hz; `bov = vent * env * 2.0f`.
- surge never fires on BOV cars: `m_surge_env = cfg.turbo_bypass_valve ? 0 : charge*(0.7+0.3*stage);`

**WattGrowl** (stututu page):
- "the boost pushes back through the spinning compressor wheel: the flow stalls, recovers and stalls again, many times a second. **Each stall is a short note.**"
- "The notes **fall in pitch** as the wheel slows and **come quicker** as the pipe empties, from about **9 to 13 a second** on small twin turbos."
- "Small twin turbos give higher, separate notes, the first ones held near **1.5 kHz**; a big single turbo starts lower and warbles down."
- BOV: "a soft rise, then a hiss that falls with the pressure" — "atmospheric pssh" vs "recirculating whoosh".

**rawcommit-dev/engine-sound-synth** code (my v6 port): gate 45 %/12 %, rate 22→9 Hz, bandpass 2.5 kHz
Q1.3 + HP 500, attack 6 ms, decay τ 0.25–0.55 s.

**Bodzijun MotorSynth**:
- `turbo_surge_phase += (12.0 + rpm_norm_turbo * 18.0) / srate` → 12–30 Hz
- `turbo_surge = sin(phase*2π) * overpump_env` → a **sine wobble on the whistle frequency** (`+ surge*220 Hz`)
- BOV: pink+white, HP filter, "very steady, long decay for the Pshhhh tail (~300 ms)", attack smoothing 0.01.

**ghurni (Rust)**: `whine_freq = spool/60`, `whine_amp = spool/20000` clamped, "hiss = noise * whine_amp * 0.15",
BOV = 150 ms noise burst through bandpass 2 kHz Q2.

## Where my attempts went wrong (against these sources)

1. **Rate direction.** Both SpartanEngine and WattGrowl say the stall rate **rises** as the pipe empties
   (SpartanEngine slews to 11 from 24–34; WattGrowl 9→13/s **quicker**). I made it fall 50→38.
2. **The chop is a pitched note, not a noise band.** Every source chirps the wheel's own tone
   (`sin(whistle_phase)`) with a short burst envelope; random noise alone gives "belt/trrrt".
3. **Pitch falls within the train** (WattGrowl: "fall in pitch as the wheel slows"; SpartanEngine scales
   the wheel shaft target down by 0.55·surge_env).
4. The flute/whistle is suppressed during surge (`whistle_gain *= 1 - 0.6*surge_env` in SpartanEngine).

## Next build (to review)

- Per chop: sine at `whistle_hz × (1.0 → 0.6 over the train)` + noise at 0.3, both × burst env
  (`exp(-t/12ms)`, random 0.7–1.0), gated by the train.
- Train: rate 24→13 Hz rising (not falling), envelope τ 0.35–0.5 s.
- Suppress the suction whistle during surge.
- BOV: 0.25–0.3 s, pink-ish hiss sweeping 3.2 k→700 Hz, soft 10 ms attack — as SpartanEngine does.
