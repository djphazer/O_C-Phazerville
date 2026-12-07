// Copyright (c) 2026, Octopus contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

/*
 * OctopusEngine.h
 *
 * Eight free-running triangle LFOs sharing one global rate.
 * Engine index 0 is the fastest LFO, index 7 the slowest (the app maps them to
 * outputs H..A). The spacing between neighbours is
 * irregular and not an integer ratio, so the pattern practically never repeats.
 *
 * Rate is given in pitch units (1536 per octave, the same scale as o_C CV
 * inputs: 1V = 1 octave). Optional drift adds a fixed per-LFO detune plus a
 * slow random walk, like the component tolerances of an analog LFO bank.
 *
 * No hardware dependencies: this header compiles on the host for unit tests.
 * It deliberately avoids libm (exp2, fmod, ...): on Teensy 4 any newly linked
 * library code lands in RAM1, which is nearly full. Rarely executed code is
 * marked OCTOPUS_COLD (= FLASHMEM, not inlined) for the same reason.
 *
 * All setters and Process() are meant to be called from the same context (the ISR).
 */

#pragma once

#include <stdint.h>

#if defined(FLASHMEM)
#define OCTOPUS_COLD FLASHMEM __attribute__((noinline))
#else
#define OCTOPUS_COLD __attribute__((noinline))
#endif

namespace octopus {

static constexpr int kNumLfos = 8;

// Rate scale: 1536 pitch units per octave (o_C CV scale, 1V = 1 octave).
static constexpr int kPitchPerOctave = 12 << 7;
// Overall rate limits (encoder + CV): -10 .. +5 octaves around the base frequencies.
static constexpr int32_t kPitchMin = -10 * kPitchPerOctave;
static constexpr int32_t kPitchMax = 5 * kPitchPerOctave;

// Spacing between neighbouring LFOs in octaves (sum = 9.87 octaves).
static constexpr float kGapOctaves[kNumLfos - 1] = {
  1.37f, 1.46f, 1.39f, 1.43f, 1.41f, 1.44f, 1.37f
};

// Base frequencies at rate 0: 10 Hz * 2^-(sum of gaps above). Precomputed.
static constexpr float kBaseFreqHz[kNumLfos] = {
  1.000000000e+01f, 3.868912484e+00f, 1.406323106e+00f, 5.366033978e-01f,
  1.991500980e-01f, 7.494250932e-02f, 2.762135864e-02f, 1.068646193e-02f
};

// Decorrelated start phases: frac((i+1) * golden ratio) * 2^32. Precomputed.
static constexpr uint32_t kStartPhase[kNumLfos] = {
  0x9E3779B9u, 0x3C6EF372u, 0xDAA66D2Cu, 0x78DDE6E5u,
  0x1715609Fu, 0xB54CDA58u, 0x53845412u, 0xF1BBCDCBu
};

// --- Drift ---
// Fixed per-LFO detune pattern in [-1, 1] ("component tolerance").
static constexpr float kStaticDetune[kNumLfos] = {
  0.62f, -0.41f, 0.87f, -0.93f, 0.15f, -0.28f, 0.74f, -0.56f
};
// At 100% drift: up to +-4% fixed detune plus up to +-3% random walk.
// Worst case +-7% keeps the LFO order intact (neighbour ratio >= 2.58).
static constexpr float kStaticDetuneMax = 0.04f;
static constexpr float kWalkMax = 0.03f;
// Random walk (Ornstein-Uhlenbeck style), updated every kDriftInterval samples
// (~61 ms at 16.67 kHz): time constant ~20 s, typical excursion ~0.5.
static constexpr int kDriftInterval = 1024;
static constexpr float kWalkLeak = 0.00307f;
static constexpr float kWalkStep = 0.0678f;

class Engine {
public:
  void Init(float sample_rate_hz) {
    sample_rate_ = sample_rate_hz;
    for (int i = 0; i < kNumLfos; ++i) {
      phase_[i] = static_cast<uint64_t>(kStartPhase[i]) << 32;
      walk_[i] = 0.0f;
      src_[i] = i;
      pitch_[i] = 0;
    }
    drift_percent_ = 0;
    drift_counter_ = 0;
    frozen_ = false;
    rng_ = 0x2545F491u;
    dirty_mask_ = kAllSlots;
    Recalculate();
  }

  // Same rate for all LFOs, each at its own base frequency.
  // Rate in pitch units (1536 per octave), clamped to [kPitchMin, kPitchMax].
  void SetPitch(int32_t pitch) {
    for (int i = 0; i < kNumLfos; ++i) SetSlot(i, src_[i], pitch);
  }

  // LFO `slot` runs at the base frequency of LFO `src` (its own phase and drift
  // stay), at the given rate.
  void SetSlot(int slot, int src, int32_t pitch) {
    src = src < 0 ? 0 : (src >= kNumLfos ? kNumLfos - 1 : src);
    pitch = ClampPitch(pitch);
    if (src != src_[slot] || pitch != pitch_[slot]) {
      src_[slot] = src;
      pitch_[slot] = pitch;
      dirty_mask_ |= 1u << slot;
    }
  }

  // Drift amount 0..100 %.
  void SetDrift(int percent) {
    percent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
    if (percent != drift_percent_) { drift_percent_ = percent; dirty_mask_ = kAllSlots; }
  }

  // Restart all LFOs at their start phases (manual reset). Rate and drift stay.
  void ResetPhases() {
    for (int i = 0; i < kNumLfos; ++i) phase_[i] = static_cast<uint64_t>(kStartPhase[i]) << 32;
  }

  // Frozen LFOs keep their phase (and thus their output value).
  void SetFrozen(bool frozen) { frozen_ = frozen; }
  bool frozen() const { return frozen_; }

  // Advance all LFOs by one sample.
  void Process() {
    if (drift_percent_ > 0 && ++drift_counter_ >= kDriftInterval) {
      drift_counter_ = 0;
      UpdateDrift();
      dirty_mask_ = kAllSlots;
    }
    if (dirty_mask_) Recalculate();
    if (!frozen_) {
      for (int i = 0; i < kNumLfos; ++i) phase_[i] += inc_[i];
    }
  }

  // Triangle output, full scale int32 (-2^31 .. 2^31-1).
  int32_t Bipolar(int i) const {
    return Triangle(static_cast<uint32_t>(phase_[i] >> 32));
  }

  uint32_t Phase(int i) const { return static_cast<uint32_t>(phase_[i] >> 32); }
  int32_t pitch(int i = 0) const { return pitch_[i]; }
  int src(int i) const { return src_[i]; }

  // Current frequency of LFO i including drift (for tests).
  double ActualFrequency(int i) const {
    return static_cast<double>(inc_[i]) / kPhaseScale * sample_rate_;
  }

  // Nominal frequency of LFO i at the given pitch, without drift (for display).
  static float Frequency(int i, int32_t pitch) {
    return static_cast<float>(kBaseFreqHz[i] * PitchMultiplier(ClampPitch(pitch)));
  }

  // Phase 0 -> minimum, 1/4 -> zero, 1/2 -> maximum, 3/4 -> zero.
  static int32_t Triangle(uint32_t p) {
    // rising half: 0 -> max, falling half: max -> 0
    const uint32_t u = (p & 0x80000000u) ? ~(p << 1) : (p << 1);
    return static_cast<int32_t>(u ^ 0x80000000u);
  }

  static int32_t ClampPitch(int32_t pitch) {
    return pitch < kPitchMin ? kPitchMin : (pitch > kPitchMax ? kPitchMax : pitch);
  }

  // 2^(pitch/1536) without libm. Relative error < 1e-9.
  static double PitchMultiplier(int32_t pitch);

  // Drift factor of LFO i (1.0 = no drift). For tests and display.
  float DriftFactor(int i) const {
    const float amount = drift_percent_ * 0.01f;
    return 1.0f + amount * (kStaticDetuneMax * kStaticDetune[i] + kWalkMax * walk_[i]);
  }

  float walk(int i) const { return walk_[i]; }

private:
  static constexpr double kPhaseScale = 18446744073709551616.0; // 2^64
  static constexpr uint32_t kAllSlots = (1u << kNumLfos) - 1;

  void Recalculate();
  void UpdateDrift();

  // Uniform random number in [-1, 1) (xorshift32).
  float Uniform() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<float>(static_cast<int32_t>(rng_)) * (1.0f / 2147483648.0f);
  }

  float sample_rate_ = 16666.0f;
  uint64_t phase_[kNumLfos] = {};
  uint64_t inc_[kNumLfos] = {};
  float walk_[kNumLfos] = {};
  int src_[kNumLfos] = {0, 1, 2, 3, 4, 5, 6, 7};
  int32_t pitch_[kNumLfos] = {};
  int drift_percent_ = 0;
  int drift_counter_ = 0;
  bool frozen_ = false;
  uint32_t dirty_mask_ = 0;
  uint32_t rng_ = 0x2545F491u;
};

// ---------------------------------------------------------------------------
// Derived signals (after the øchd expander). All take and return full-scale
// bipolar values (-2^31 .. 2^31-1), like Engine::Bipolar().
// ---------------------------------------------------------------------------

enum Source { SRC_LFO, SRC_RECT, SRC_MIN, SRC_MAX, SRC_TRIG, SRC_RANDOM, SRC_COUNT };

// Full-wave rectified: |x| spread over the full range (twice the rate,
// unipolar shape). 0 -> minimum, +-peak -> maximum.
inline int32_t Rectify(int32_t x) {
  const int64_t a = (x < 0) ? -static_cast<int64_t>(x) : static_cast<int64_t>(x); // 0..2^31
  const int64_t v = a * 2 - 2147483648LL;
  return v > 2147483647LL ? 2147483647 : static_cast<int32_t>(v);
}

inline int32_t MinOf(int32_t a, int32_t b) { return a < b ? a : b; }
inline int32_t MaxOf(int32_t a, int32_t b) { return a > b ? a : b; }

// 4-bit stepped value (16 levels over the full range) from four sign bits,
// like an R-2R ladder fed by four LFOs. msb should be the slowest LFO, so the
// value moves mostly in small steps.
inline int32_t Random4(bool msb, bool b2, bool b1, bool lsb) {
  const int n = (msb ? 8 : 0) | (b2 ? 4 : 0) | (b1 ? 2 : 0) | (lsb ? 1 : 0);
  return static_cast<int32_t>(static_cast<int64_t>(n) * 286331153LL - 2147483648LL); // 286331153 = (2^32-1)/15
}

// Cascaded trigger: fires when an LFO crosses zero upwards while its faster
// neighbour is positive. Gives irregular, related rhythms without randomness.
inline bool CascadeTrigger(int32_t prev, int32_t cur, int32_t neighbour) {
  return prev < 0 && cur >= 0 && neighbour > 0;
}

// ---------------------------------------------------------------------------
// SYNC mode: eight clocked LFOs without drift.
//
// All phases are derived from one shared position (pulse count + fraction of
// the current pulse), so the LFOs can never drift apart; they all meet on
// common downbeats. A rising-edge clock (or the internal clock) advances the
// pulse count; the fraction is interpolated from the measured pulse period and
// clamped below 1, so if the clock stops the LFOs wait at the next boundary.
// ---------------------------------------------------------------------------

struct Ratio {
  uint16_t num; // LFO cycles ...
  uint16_t den; // ... per this many beats
};

enum Grid { GRID_BIN, GRID_ODD, GRID_TRI, GRID_BARS, GRID_COUNT };

// Divisions per grid, LFO 1 (fastest) .. LFO 8 (slowest), relative to one beat.
static constexpr Ratio kGrids[GRID_COUNT][kNumLfos] = {
  // BIN:  x4, x2, 1, /2, /4, /8, /16, /32
  { {4, 1}, {2, 1}, {1, 1}, {1, 2}, {1, 4}, {1, 8}, {1, 16}, {1, 32} },
  // ODD:  x2, 1, /3, /5, /7, /11, /13, /16
  { {2, 1}, {1, 1}, {1, 3}, {1, 5}, {1, 7}, {1, 11}, {1, 13}, {1, 16} },
  // TRI:  x3, x3/2, 1, /3, /6, /12, /24, /48
  { {3, 1}, {3, 2}, {1, 1}, {1, 3}, {1, 6}, {1, 12}, {1, 24}, {1, 48} },
  // BARS (4/4): 1, 2, 4, 8, 16, 32, 64, 128 bars
  { {1, 4}, {1, 8}, {1, 16}, {1, 32}, {1, 64}, {1, 128}, {1, 256}, {1, 512} },
};

// Every division used by any grid, slowest first. Per-output speed in SYNC
// mode picks from this list.
static constexpr int kNumDivisions = 23;
static constexpr Ratio kDivisions[kNumDivisions] = {
  {1, 512}, {1, 256}, {1, 128}, {1, 64}, {1, 48}, {1, 32}, {1, 24}, {1, 16},
  {1, 13}, {1, 12}, {1, 11}, {1, 8}, {1, 7}, {1, 6}, {1, 5}, {1, 4},
  {1, 3}, {1, 2}, {1, 1}, {3, 2}, {2, 1}, {3, 1}, {4, 1}
};

// Index of a ratio in kDivisions, or -1.
inline int DivisionIndex(Ratio r) {
  for (int i = 0; i < kNumDivisions; ++i) {
    if (kDivisions[i].num == r.num && kDivisions[i].den == r.den) return i;
  }
  return -1;
}

static constexpr int kMaxShift = 4;      // grid shift range: x16 .. /16
static constexpr int kMaxPpqn = 24;

class SyncClock {
public:
  // A reset up to this many ticks after a pulse refers to that pulse (reset and
  // clock usually arrive together, in either order). 2 ms.
  static constexpr uint32_t kResetWindow = 33;

  void Init() {
    pulses_ = 0;
    ticks_since_ = 0;
    ticks_since_anchor_ = 0;
    measured_period_ = 0;
    last_interval_ = 0;
    prev_interval_ = 0;
    period_ = 0;
    pair_period_ = 0;
    have_pulse_ = false;
    pending_downbeat_ = false;
    accept_next_ = false;
    ppqn_ = 1;
  }

  void SetPpqn(int ppqn) { ppqn_ = ppqn < 1 ? 1 : (ppqn > kMaxPpqn ? kMaxPpqn : ppqn); }
  int ppqn() const { return ppqn_; }

  // Call once per ISR tick.
  //  pulse:       clock pulse (rising edge) on this tick
  //  reset:       reset on this tick
  //  period_hint: known pulse period in ticks (internal clock), or 0 to measure
  //
  // Reset: if the last pulse came at most kResetWindow ticks ago, that pulse
  // becomes the downbeat (no jump). Otherwise the LFOs wait at the start and the
  // next pulse becomes the downbeat (a reset mid-beat never jumps either).
  void Tick(bool pulse, bool reset, uint32_t period_hint) {
    if (ticks_since_ < 0xFFFFFFFFu) ++ticks_since_;
    if (ticks_since_anchor_ < 0xFFFFFFFFu) ++ticks_since_anchor_;

    if (reset) {
      pulses_ = 0;
      if (!pulse && have_pulse_ && ticks_since_ <= kResetWindow) {
        ticks_since_anchor_ = ticks_since_;
        pending_downbeat_ = false;
      } else {
        pending_downbeat_ = true;
      }
    }

    if (pulse) {
      if (have_pulse_) MeasureInterval(ticks_since_);
      if (pending_downbeat_) {
        pending_downbeat_ = false;
        pulses_ = 0;
      } else {
        ++pulses_;
      }
      ticks_since_ = 0;
      if ((pulses_ & 1) == 0) ticks_since_anchor_ = 0;
      have_pulse_ = true;
    }

    period_ = period_hint ? period_hint : measured_period_;
    pair_period_ = period_hint ? 2 * period_hint
                 : (prev_interval_ ? prev_interval_ + last_interval_ : 2 * measured_period_);
  }

  // Position since the downbeat in 1/65536 pulses.
  // Interpolated over pulse pairs: the position runs evenly from one even pulse
  // to the next and is re-aligned there, so swung clocks (alternating long and
  // short pulses) move smoothly. It is clamped just below the next even pulse,
  // so if the clock stops the LFOs wait there. Waiting for a downbeat after a
  // reset: 0.
  uint64_t Position16() const {
    if (pending_downbeat_) return 0;
    const uint64_t anchor = pulses_ & ~static_cast<uint64_t>(1);
    uint64_t f;
    if (pair_period_) {
      f = (static_cast<uint64_t>(ticks_since_anchor_) << 17) / pair_period_;
      if (f > 131071) f = 131071;
    } else {
      f = (pulses_ & 1) ? 65536 : 0; // no timing yet: step with the pulses
    }
    return anchor * 65536 + f;
  }

  // Clock considered stopped after 4 missing pulses (or before the first period is known).
  bool running() const { return period_ && ticks_since_ <= 4 * period_; }
  bool waiting_for_downbeat() const { return pending_downbeat_; }

  uint64_t pulses() const { return pulses_; }
  uint32_t period() const { return period_; }

  // Tempo in BPM for display (ISR tick = 60 us), 0 if unknown.
  float Bpm() const {
    if (!period_) return 0.0f;
    return 1000000.0f / (static_cast<float>(period_) * ppqn_);
  }

  // Phase (0..2^32-1) of an LFO with the given ratio, shifted by 2^shift.
  uint32_t Phase(Ratio r, int shift) const;

private:
  // Pulse period = average of the last two intervals (smooths jitter).
  // After a pause (interval > 4 periods) the interval is discarded; the next
  // one is always accepted, so a real tempo drop is not mistaken for pauses.
  void MeasureInterval(uint32_t interval) {
    const bool gap = measured_period_ && !accept_next_ &&
                     static_cast<uint64_t>(interval) > 4ull * measured_period_;
    if (gap) {
      prev_interval_ = 0;
      last_interval_ = 0;
      accept_next_ = true;
      return;
    }
    accept_next_ = false;
    prev_interval_ = last_interval_;
    last_interval_ = interval;
    measured_period_ = prev_interval_
        ? static_cast<uint32_t>((static_cast<uint64_t>(prev_interval_) + last_interval_) / 2)
        : last_interval_;
  }

  uint64_t pulses_ = 0;
  uint32_t ticks_since_ = 0;         // since the last pulse
  uint32_t ticks_since_anchor_ = 0;  // since the last even pulse
  uint32_t measured_period_ = 0;
  uint32_t last_interval_ = 0;
  uint32_t prev_interval_ = 0;
  uint32_t period_ = 0;              // per pulse
  uint32_t pair_period_ = 0;         // per two pulses
  bool have_pulse_ = false;
  bool pending_downbeat_ = false;
  bool accept_next_ = false;
  int ppqn_ = 1;
};

// --- Rarely executed functions ---
// Defined outside the class on purpose: FLASHMEM on in-class (implicitly
// inline) member functions is dropped by the toolchain, so they would end up
// in RAM1. Non-inline definitions in a header are fine here because this
// header is included by exactly one translation unit (OC_apps.cpp, or the
// host test).

OCTOPUS_COLD double Engine::PitchMultiplier(int32_t pitch) {
  // floor division by kPitchPerOctave, also for negative values
  const int32_t octave = (pitch >= 0) ? (pitch / kPitchPerOctave)
                                      : -((-pitch + kPitchPerOctave - 1) / kPitchPerOctave);
  const double f = static_cast<double>(pitch - octave * kPitchPerOctave) / kPitchPerOctave; // [0, 1)
  // 2^f = e^(f ln2), Taylor series to the 10th power (error < 5e-10 for f < 1)
  const double x = f * 0.69314718055994531;
  double m = 1.0 + x * (1.0 + x / 2 * (1.0 + x / 3 * (1.0 + x / 4 * (1.0 + x / 5 * (1.0 + x / 6 *
             (1.0 + x / 7 * (1.0 + x / 8 * (1.0 + x / 9 * (1.0 + x / 10)))))))));
  for (int32_t o = 0; o < octave; ++o) m *= 2.0;
  for (int32_t o = 0; o > octave; --o) m *= 0.5;
  return m;
}

OCTOPUS_COLD void Engine::Recalculate() {
  const double samples_to_phase = kPhaseScale / sample_rate_;
  // most slots usually share one pitch: reuse the multiplier
  int32_t last_pitch = 0;
  double multiplier = 0.0;
  bool have_multiplier = false;
  for (int i = 0; i < kNumLfos; ++i) {
    if (!(dirty_mask_ & (1u << i))) continue;
    if (!have_multiplier || pitch_[i] != last_pitch) {
      last_pitch = pitch_[i];
      multiplier = PitchMultiplier(last_pitch);
      have_multiplier = true;
    }
    inc_[i] = static_cast<uint64_t>(kBaseFreqHz[src_[i]] * multiplier * DriftFactor(i) * samples_to_phase);
  }
  dirty_mask_ = 0;
}

// Runs every tick in SYNC mode, but from flash: RAM1 is the scarcer resource.
OCTOPUS_COLD uint32_t SyncClock::Phase(Ratio r, int shift) const {
  shift = shift < -kMaxShift ? -kMaxShift : (shift > kMaxShift ? kMaxShift : shift);
  uint32_t num = r.num;
  uint32_t den = r.den;
  if (shift > 0) num <<= shift;
  else if (shift < 0) den <<= -shift;

  // One LFO cycle lasts den/num beats = ppqn*den/num pulses.
  // Position within (ppqn*den) pulses, in 1/65536 pulse units:
  const uint64_t pulses_per_den = static_cast<uint64_t>(ppqn_) * den;
  const uint64_t span = pulses_per_den * 65536u;
  const uint64_t pos = Position16() % span;
  // cycles completed = pos * num / span; keep the fraction
  const uint64_t r_pos = (pos * num) % span;
  return static_cast<uint32_t>(static_cast<double>(r_pos) / static_cast<double>(span) * 4294967296.0);
}

OCTOPUS_COLD void Engine::UpdateDrift() {
  for (int i = 0; i < kNumLfos; ++i) {
    float w = walk_[i];
    w += -w * kWalkLeak + kWalkStep * Uniform();
    walk_[i] = w < -1.0f ? -1.0f : (w > 1.0f ? 1.0f : w);
  }
}

} // namespace octopus
