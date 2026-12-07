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
 * Octopus - eight triangle LFOs on one global rate.
 *
 * Modes (A + right encoder on the main page):
 *   FREE   free-running LFOs with irregular spacing and optional drift
 *   BIN / ODD / TRI / BARS
 *          clocked LFOs at fixed divisions, no drift (SYNC)
 *
 * Outputs A-H: slowest (A) .. fastest (H), shown left to right as bars,
 * named "LFO A".."LFO H" in the I/O view. (Inside the engine, index 0 is the
 * fastest LFO; SlotOf() converts.)
 *
 * Main page:
 *   Left encoder:          rate (FREE only, 1/16 octave steps, +-4 octaves)
 *   Left encoder push:     drift on/off (FREE only)
 *   Right encoder:         select (mark) a bar/output; after 4 s the arrow turns
 *                          into a short line (buttons act on the defaults again),
 *                          the next turn brings the arrow back at that output
 *   Right encoder push:    edit the marked output (see below)
 *   A + right encoder:     mode
 *
 * Editing an output (the bar blinks while it differs from the defaults):
 *   Left encoder:          parameter: Speed, Source, Level, CV Atten
 *   Right encoder:         value; a dot before it marks the default. While it
 *                          differs, the header shows the default with a dot.
 *   Left encoder push:     parameter back to Std
 *   Right encoder push:    done
 *   Speed: FREE = the speed of another output (own phase and drift stay),
 *          SYNC = any division of any grid.
 *   Source: LFO, Rect (rectified, double rate), Min / Max (with the next
 *          faster output), Trig (cascaded triggers: rising zero crossing while
 *          the faster neighbour is positive), Rnd (4-bit steps from the signs
 *          of four neighbouring outputs) - after the øchd expander.
 *   Outputs that differ from the defaults get a dot under their bar.
 *
 * Anywhere:
 *   A:                     reset (FREE: restart all LFOs, SYNC: back to the downbeat)
 *   B:                     hold on/off (latching, like the negative-CV hold)
 *   X + left / right enc:  default drift amount / CV attenuverter (right: of
 *                          the selected output, if one is selected)
 *   X:                     FREE <-> last used SYNC grid; while editing an
 *                          output: all its values back to the defaults
 *   Y:                     polarity (bipolar/unipolar) of the selected output,
 *                          or the default for all when none is selected
 *   Y + left encoder:      output level (selected output, or the default)
 *   X + Y:                 setup page (default values) on/off
 *   Z:                     internal clock Stop -> Arm -> Start (like Quadrants)
 *   A + B:                 internal clock setup (BPM etc.), A or B closes it
 *
 * Setup page = defaults (left encoder: select, right encoder: change,
 * right push or X + Y: back):
 *   CV In      rate CV input, Off / CV1..CV8
 *              FREE: 1V = 1 octave; SYNC: phase offset, 5V = 1 cycle
 *   CV Atten   default CV amount, -100..+100 %
 *   Hold below LFOs stop while the attenuated CV is below this voltage
 *   Drift      fixed detune + slow random walk, 0..100 % (FREE)
 *   Clock      SYNC clock: INT (Phazerville internal clock) or TR1..TR4
 *   PPQN       pulses per beat for an external clock on TR1..TR4
 *   Reset      SYNC reset input: Off / TR1..TR4
 *   Level      default output level, 1..10 V peak
 *   (Polarity is on the Y button.)
 *
 * Outputs are written straight to the hardware frame at the end of Process(),
 * so the shared Hemisphere output attenuation/slew settings don't apply here,
 * and Octopus never modifies any shared Hemisphere/Quadrants state. Trigger
 * inputs are read raw from the hardware frame for the same reason.
 *
 * Memory: on T4.1 RAM1 (code) is nearly full. Only the ISR entry (Process,
 * Controller) stays in RAM; everything else is FLASHMEM, defined out of class.
 */

#include "OctopusEngine.h"

OC_APP_CLASS(AppOctopus, TWOCCS("OP"), "Octopus", "8x LFO"),
  public HSApplication {
public:
  // 64 bytes, versioned, with room for later settings (see SaveAppData)
  OC_APP_INTERFACE_DECLARE(AppOctopus, 64);

  static constexpr int kNumOutputs = octopus::kNumLfos;

  // encoder rate: 1/16 octave steps, +-4 octaves
  static constexpr int kRateStepsPerOctave = 16;
  static constexpr int kRateMin = -4 * kRateStepsPerOctave;
  static constexpr int kRateMax = 4 * kRateStepsPerOctave;
  static constexpr int kPitchPerRateStep = octopus::kPitchPerOctave / kRateStepsPerOctave;

  // output level in volts (peak)
  static constexpr int kLevelMin = 1;
  static constexpr int kLevelMax = 10;

  // hold threshold in 0.5V steps (1..12 -> -0.5V..-6.0V), 0 = off
  static constexpr int kHoldMax = 12;
  static constexpr int kHoldStep = ONE_OCTAVE / 2;
  static constexpr int kHoldHysteresis = ONE_OCTAVE / 20; // 50 mV

  // modes: 0 = FREE, 1.. = SYNC grids
  static constexpr int kModeFree = 0;
  static constexpr int kModeCount = 1 + octopus::GRID_COUNT;

  // clock / reset sources: 0 = INT (clock) or Off (reset), 1..4 = TR1..TR4
  static constexpr int kTrigInputs = 4;

  // short output glide when switching modes, to avoid hard jumps (~20 ms)
  static constexpr int kGlideTicks = 333;
  static constexpr int kGlideShift = 5; // 1/32 per tick

  // defaults
  static constexpr int kDefaultCvInput = 1;  // CV1
  static constexpr int kDefaultAtten = 100;  // %
  static constexpr int kDefaultHold = 8;     // -4.0V
  static constexpr int kDefaultDrift = 25;   // %
  static constexpr int kDefaultPpqn = 1;
  static constexpr int kDefaultReset = 2;    // TR2
  static constexpr int kDefaultLevel = 5;    // V

  static constexpr uint8_t kStorageVersion = 2;

  // bar display geometry
  static constexpr int kBarTop = 12;
  static constexpr int kBarHalfHeight = 19;
  static constexpr int kBarCenterY = kBarTop + kBarHalfHeight;
  static constexpr int kBarPitch = 16;
  static constexpr int kBarWidth = 10;

  enum SetupItem {
    SETUP_CV_INPUT, SETUP_CV_ATTEN, SETUP_HOLD, SETUP_DRIFT,
    SETUP_CLOCK, SETUP_PPQN, SETUP_RESET, SETUP_LEVEL, SETUP_POLARITY,
    SETUP_ITEM_COUNT
  };
  static constexpr int kSetupRows = 4; // visible rows
  // Polarity is on the Y button, not on the setup page (it stays the last item).
  static constexpr int kSetupPageItems = SETUP_POLARITY;

  // Polarity is on the Y button, not in the edit list (it stays the last param).
  enum OutputParam { PARAM_SPEED, PARAM_SOURCE, PARAM_LEVEL, PARAM_CV, PARAM_POLARITY, PARAM_COUNT };
  static constexpr int kEditParams = PARAM_POLARITY;

  // Per-output settings; every field has a "Std" value that follows the defaults.
  static constexpr int kStd = -128;
  struct OutputSettings {
    int8_t speed = -1;         // FREE: -1 = own, else output index whose speed to use
    int8_t division = -1;      // SYNC: -1 = own grid division, else index into kDivisions
    int8_t level = 0;          // 0 = Std, else 1..10 V
    int8_t polarity = 0;       // 0 = Std, 1 = bipolar, 2 = unipolar
    int8_t cv_amount = kStd;   // kStd = Std, else -100..100 %
    int8_t source = 0;         // octopus::Source, 0 = the LFO itself
  };

  void Start();
  void Resume() { }

  // ISR context. The work happens in Tick(), which lives in flash: RAM1 has
  // almost no room left, and ~1-2 KB of hot code stays in the 32 KB I-cache.
  void Controller() { Tick(); }

  void View() const;

private:
  static constexpr int kBeatFlashTicks = 1000; // ~60 ms
  static constexpr uint32_t kOverlayMs = 1200;
  static constexpr uint32_t kMarkMs = 4000;
  static constexpr uint32_t kBlinkMs = 500;

  octopus::Engine engine_;
  octopus::SyncClock sync_;

  // settings (written by UI, read by ISR; word-sized or bytes)
  int rate_ = 0;
  int cv_input_ = kDefaultCvInput;
  int cv_atten_ = kDefaultAtten;
  int hold_ = kDefaultHold;
  int drift_ = kDefaultDrift;
  bool drift_enabled_ = true;
  int mode_ = kModeFree;
  int last_sync_mode_ = 1;   // X toggles FREE <-> this grid (1 = BIN)
  int clock_src_ = 0;
  int ppqn_ = kDefaultPpqn;
  int reset_src_ = kDefaultReset;
  int level_ = kDefaultLevel;
  bool unipolar_ = false;
  OutputSettings out_[kNumOutputs];

  // performance state (not saved)
  bool hold_latched_ = false;            // B button
  volatile bool reset_request_ = false;  // A button, consumed by the ISR

  // UI state
  bool setup_page_ = false;
  int setup_cursor_ = 0;
  bool clock_setup_ = false;     // internal clock setup overlay (A + B)
  int overlay_item_ = -1;        // setup item shown in the quick-edit overlay
  int overlay_output_ = -1;      // output shown in the overlay, -1 = defaults
  int overlay_param_ = PARAM_POLARITY; // its parameter (OutputParam)
  uint32_t overlay_until_ = 0;   // millis() until the overlay disappears
  int marked_ = -1;              // selected output (stays after the arrow times out), -1 = none
  uint32_t mark_until_ = 0;      // millis() until the mark disappears
  bool editing_ = false;         // editing the marked output
  int edit_param_ = PARAM_SPEED;

  // ISR state
  bool holding_ = false;     // cv hold or latched hold
  bool cv_holding_ = false;  // cv below threshold (with hysteresis)
  bool was_holding_ = false;
  bool int_clock_running_ = false;
  bool clock_primed_ = false;
  int active_mode_ = kModeFree;
  int glide_ = 0;
  int beat_flash_ = 0;
  uint32_t trig_edges_ = 0;
  int32_t cv_value_ = 0;                   // CV at the default amount (hold, display)
  int32_t out_values_[kNumOutputs] = {};   // by output, A = slowest
  int32_t core_[kNumOutputs] = {};         // LFO values before the source, by output
  int32_t prev_core_[kNumOutputs] = {};    // previous tick (trigger edges)
  int trig_ticks_[kNumOutputs] = {};       // remaining trigger pulse length
  static constexpr int kTrigTicks = 83;    // ~5 ms

  // engine slot of an output: engine index 0 is the fastest LFO
  static int SlotOf(int output) { return kNumOutputs - 1 - output; }

  // effective per-output values (Std -> default)
  int LevelOf(int o) const { return out_[o].level ? out_[o].level : level_; }
  bool UnipolarOf(int o) const { return out_[o].polarity ? (out_[o].polarity == 2) : unipolar_; }
  int CvAmountOf(int o) const { return out_[o].cv_amount != kStd ? out_[o].cv_amount : cv_atten_; }
  octopus::Ratio RatioOf(int o, int grid) const {
    return out_[o].division >= 0 ? octopus::kDivisions[out_[o].division]
                                 : octopus::kGrids[grid][SlotOf(o)];
  }
  bool Customized(int o) const;

  // Effective polarity and peak output value (defined below, in flash).
  bool OutUnipolar(int o) const;
  int32_t AmplitudeOf(int o) const;

  // Full-scale triangle -> output value (1536 per volt) at the output's level/polarity.
  // Always inlined into its (flash) callers, so no separate copy ends up in RAM.
  __attribute__((always_inline)) int32_t ScaleToOutput(int o, int32_t bipolar) const {
    const int64_t amplitude = AmplitudeOf(o);
    int32_t v;
    if (OutUnipolar(o)) {
      // -2^31..2^31-1 -> 0..2^32-1 -> 0..+level
      const uint32_t u = static_cast<uint32_t>(bipolar) ^ 0x80000000u;
      v = static_cast<int32_t>((static_cast<int64_t>(u) * amplitude) >> 32);
    } else {
      v = static_cast<int32_t>((static_cast<int64_t>(bipolar) * amplitude) >> 31);
    }
    return constrain(v, HEMISPHERE_MIN_CV, HEMISPHERE_MAX_CV);
  }

  // Output with a short glide after a mode change.
  __attribute__((always_inline)) void SetOutput(int o, int32_t bipolar) {
    const int32_t target = ScaleToOutput(o, bipolar);
    if (glide_ > 1) out_values_[o] += (target - out_values_[o]) >> kGlideShift;
    else out_values_[o] = target;
  }

  // SYNC: CV shifts the phase, 5V = one full cycle of each LFO.
  static constexpr int kPhaseOffsetVolts = 5;
  static uint32_t SyncPhaseOffset(int32_t cv) {
    const int64_t offset = static_cast<int64_t>(cv) * 4294967296LL / (kPhaseOffsetVolts * ONE_OCTAVE);
    return static_cast<uint32_t>(offset); // wraps around the cycle
  }

  bool MarkActive() const {
    return marked_ >= 0 && (editing_ || static_cast<int32_t>(millis() - mark_until_) < 0);
  }

  void Tick();
  void ComputeSyncCore(int grid, int32_t cv_raw);
  void DeriveOutputs(bool jump);
  void SetDefaults();
  void DrawMainPage() const;
  void DrawSetupPage() const;
  void DrawBars() const;
  void DrawFreeInfo() const;
  void DrawSyncInfo() const;
  void DrawEditInfo() const;
  void DrawClockState() const;
  void DrawOverlay() const;
  void QuickEdit(int item, int direction);
  void TogglePolarity();
  void ChangeSetting(int item, int direction);
  void ChangeOutputParam(int o, int param, int direction);
  void ResetOutputParam(int o, int param);
  int FormatOutputParam(char *buf, int o, int param) const;
  bool ParamIsStd(int o, int param) const;
  int FormatDefaultParam(char *buf, int o, int param) const;
  static int FormatRate(char *buf, float hz);
  static int FormatRatio(char *buf, octopus::Ratio r);
  static int FormatSetting(char *buf, int item, const AppOctopus &app);
};

// --- helpers --------------------------------------------------------------

// Appends a non-negative integer with at least min_digits digits (zero padded).
FLASHMEM static char *OctopusAppendUint(char *p, int v, int min_digits) {
  char tmp[10];
  int n = 0;
  do { tmp[n++] = static_cast<char>('0' + v % 10); v /= 10; } while (v > 0 && n < 10);
  while (n < min_digits && n < 10) tmp[n++] = '0';
  while (n) *p++ = tmp[--n];
  return p;
}

FLASHMEM static char *OctopusAppendStr(char *p, const char *s) {
  while (*s) *p++ = *s++;
  return p;
}

// Small round dot (4x4) left of a text at (x, y): marks a default value.
FLASHMEM static void OctopusDrawDefaultDot(int text_x, int text_y) {
  const int x = text_x - 6;
  const int y = text_y + 2;
  gfxRect(x, y + 1, 4, 2);
  gfxRect(x + 1, y, 2, 4);
}

// "+100%" / "-35%"
FLASHMEM static char *OctopusAppendPercent(char *p, int v) {
  *p++ = (v < 0) ? '-' : '+';
  p = OctopusAppendUint(p, v < 0 ? -v : v, 1);
  *p++ = '%';
  return p;
}

static constexpr uint8_t kOctopusPpqnValues[] = {1, 2, 4, 8, 12, 24};
static constexpr int kOctopusPpqnCount = sizeof(kOctopusPpqnValues) / sizeof(kOctopusPpqnValues[0]);
static const char * const kOctopusModeNames[AppOctopus::kModeCount] = {
  "FREE", "BIN", "ODD", "TRI", "BARS"
};
static const char * const kOctopusSetupLabels[AppOctopus::SETUP_ITEM_COUNT] = {
  "CV In", "CV Atten", "Hold below", "Drift", "Clock", "PPQN", "Reset", "Level", "Polarity"
};
static const char * const kOctopusParamLabels[AppOctopus::PARAM_COUNT] = {
  "Speed", "Source", "Level", "CV Atten", "Polarity"
};
static const char * const kOctopusSourceNames[octopus::SRC_COUNT] = {
  "LFO", "Rect", "Min", "Max", "Trig", "Rnd"
};

// --- ISR helpers (in flash, see header comment) ------------------------------

// Unipolar-only hardware (no negative range) is always unipolar.
FLASHMEM __attribute__((noinline)) bool AppOctopus::OutUnipolar(int o) const {
  return UnipolarOf(o) || HEMISPHERE_MIN_CV >= 0;
}

// Peak output value (1536 per volt) of an output: its level, limited to what
// the hardware can do (O.R.N.8: +-10V; other T4.1 boards e.g. -3..+6V), so the
// waveform is scaled down instead of being clipped.
FLASHMEM __attribute__((noinline)) int32_t AppOctopus::AmplitudeOf(int o) const {
  int32_t amplitude = LevelOf(o) * ONE_OCTAVE;
  const int32_t limit = OutUnipolar(o) ? HEMISPHERE_MAX_CV
                                       : min(static_cast<int32_t>(HEMISPHERE_MAX_CV), static_cast<int32_t>(-HEMISPHERE_MIN_CV));
  if (amplitude > limit) amplitude = limit;
  return amplitude > 0 ? amplitude : 1;
}

FLASHMEM __attribute__((noinline)) void AppOctopus::Tick() {
  // --- rate CV and hold
  int32_t cv_raw = 0;
  const int in = cv_input_;
  if (in > 0 && in <= ADC_CHANNEL_COUNT) cv_raw = frame.In(in - 1);
  const int32_t cv = cv_raw * cv_atten_ / 100;
  cv_value_ = cv;

  const int hold = hold_;
  if (hold > 0) {
    const int32_t threshold = -hold * kHoldStep;
    if (!cv_holding_ && cv <= threshold) cv_holding_ = true;
    else if (cv_holding_ && cv > threshold + kHoldHysteresis) cv_holding_ = false;
  } else {
    cv_holding_ = false;
  }
  holding_ = cv_holding_ || hold_latched_;

  // --- manual reset (A button)
  bool reset = false;
  if (reset_request_) {
    reset_request_ = false;
    reset = true;
    engine_.ResetPhases();
  }

  // --- clock
  bool pulse = false;
  uint32_t period_hint = 0;
  const int clock = clock_src_;
  if (clock == 0) {
    const bool run = clock_m.IsRunning();
    // internal clock (re)started -> downbeat. On the very first tick only
    // take over the state: a clock that is already running is not a restart.
    if (run && !int_clock_running_ && clock_primed_) reset = true;
    int_clock_running_ = run;
    clock_primed_ = true;
    pulse = run && clock_m.Tock(HS::ClockManager::ONE_BEAT_CLOCK);
    period_hint = clock_m.GetTempoTicks();
    sync_.SetPpqn(1);
  } else {
    int_clock_running_ = false;
    pulse = trig_edges_ & DIGITAL_INPUT_MASK(clock - 1);
    sync_.SetPpqn(ppqn_);
  }
  const int rst = reset_src_;
  if (rst > 0 && (trig_edges_ & DIGITAL_INPUT_MASK(rst - 1))) reset = true;
  sync_.Tick(pulse, reset, period_hint);
  if (pulse) beat_flash_ = kBeatFlashTicks;
  else if (beat_flash_) --beat_flash_;

  // --- free engine (always running, so switching back to FREE is seamless)
  engine_.SetFrozen(holding_);
  engine_.SetDrift(drift_enabled_ ? drift_ : 0);
  const int32_t base_pitch = rate_ * kPitchPerRateStep;
  for (int o = 0; o < kNumOutputs; ++o) {
    const int speed = out_[o].speed;
    const int src = SlotOf(speed >= 0 ? speed : o);
    engine_.SetSlot(SlotOf(o), src, base_pitch + cv_raw * CvAmountOf(o) / 100);
  }
  engine_.Process();

  // --- outputs
  // jumps of the LFO values must not look like zero crossings (Trig source)
  bool jump = reset || (was_holding_ && !holding_);
  was_holding_ = holding_;
  const int mode = mode_;
  if (mode != active_mode_) {
    active_mode_ = mode;
    glide_ = kGlideTicks;
    jump = true;
  }
  if (mode == kModeFree) {
    for (int o = 0; o < kNumOutputs; ++o) core_[o] = engine_.Bipolar(SlotOf(o));
  } else if (!holding_) {
    ComputeSyncCore(mode - 1, cv_raw);
  }
  DeriveOutputs(jump);
  if (glide_) --glide_;
}

FLASHMEM __attribute__((noinline)) void AppOctopus::ComputeSyncCore(int grid, int32_t cv_raw) {
  for (int o = 0; o < kNumOutputs; ++o) {
    const uint32_t offset = SyncPhaseOffset(cv_raw * CvAmountOf(o) / 100);
    const uint32_t phase = sync_.Phase(RatioOf(o, grid), 0) + offset;
    core_[o] = octopus::Engine::Triangle(phase);
  }
}

// Each output's source (expander functions). The neighbour is the next faster
// output (H uses G). Rnd uses four neighbouring outputs starting at this one
// (E..H for F, G, H); the slowest of them is the msb.
FLASHMEM __attribute__((noinline)) void AppOctopus::DeriveOutputs(bool jump) {
  for (int o = 0; o < kNumOutputs; ++o) {
    const int nb = (o < kNumOutputs - 1) ? o + 1 : o - 1;
    const int32_t x = core_[o];
    switch (out_[o].source) {
      case octopus::SRC_RECT: SetOutput(o, octopus::Rectify(x)); break;
      case octopus::SRC_MIN:  SetOutput(o, octopus::MinOf(x, core_[nb])); break;
      case octopus::SRC_MAX:  SetOutput(o, octopus::MaxOf(x, core_[nb])); break;
      case octopus::SRC_RANDOM: {
        const int b = (o <= kNumOutputs - 4) ? o : kNumOutputs - 4;
        SetOutput(o, octopus::Random4(core_[b] >= 0, core_[b + 1] >= 0,
                                      core_[b + 2] >= 0, core_[b + 3] >= 0));
        break;
      }
      case octopus::SRC_TRIG:
        // gate at the output level, 0V otherwise (no glide, no polarity)
        if (!jump && octopus::CascadeTrigger(prev_core_[o], x, core_[nb])) trig_ticks_[o] = kTrigTicks;
        out_values_[o] = trig_ticks_[o] ? AmplitudeOf(o) : 0;
        if (trig_ticks_[o]) --trig_ticks_[o];
        break;
      default: SetOutput(o, x); break;
    }
  }
  for (int o = 0; o < kNumOutputs; ++o) prev_core_[o] = core_[o];
}

// --- lifecycle / storage -----------------------------------------------------

FLASHMEM void AppOctopus::SetDefaults() {
  rate_ = 0;
  cv_input_ = kDefaultCvInput;
  cv_atten_ = kDefaultAtten;
  hold_ = kDefaultHold;
  drift_ = kDefaultDrift;
  drift_enabled_ = true;
  mode_ = kModeFree;
  last_sync_mode_ = 1;
  clock_src_ = 0;
  ppqn_ = kDefaultPpqn;
  reset_src_ = kDefaultReset;
  level_ = kDefaultLevel;
  unipolar_ = false;
  for (int o = 0; o < kNumOutputs; ++o) out_[o] = OutputSettings();
}

FLASHMEM void AppOctopus::Start() {
  SetDefaults();
  hold_latched_ = false;
  reset_request_ = false;
  holding_ = false;
  cv_holding_ = false;
  was_holding_ = false;
  int_clock_running_ = false;
  clock_primed_ = false;
  active_mode_ = kModeFree;
  glide_ = 0;
  beat_flash_ = 0;
  trig_edges_ = 0;
  cv_value_ = 0;
  setup_page_ = false;
  setup_cursor_ = 0;
  clock_setup_ = false;
  overlay_item_ = -1;
  overlay_output_ = -1;
  overlay_until_ = 0;
  marked_ = -1;
  mark_until_ = 0;
  editing_ = false;
  edit_param_ = PARAM_SPEED;
  for (int o = 0; o < kNumOutputs; ++o) {
    out_values_[o] = 0;
    core_[o] = 0;
    prev_core_[o] = 0;
    trig_ticks_[o] = 0;
  }
  engine_.Init(OC_CORE_ISR_FREQ);
  sync_.Init();
}

FLASHMEM void AppOctopus::Init() {
  BaseStart();
}

// Layout (64 bytes), version 2:
//  0 version          1-2 rate (int16)   3 cv input     4 cv atten (int8)
//  5 hold             6 drift            7 drift disabled (0 = drift on)
//  8 mode (0 = FREE)  9 clock (0 = INT)  10 ppqn (0 = default)
//  11 reset (0 = default TR2, 1 = Off, 2..5 = TR1..TR4)
//  12 level in V (0 = default 5V)   13 polarity (0 = bipolar, 1 = unipolar)
//  14 last SYNC grid for the X button (0 = default BIN, else mode 1..4)
//  15 reserved
//  16-55 per output A..H, 5 bytes each:
//        speed (0 = own, n = output n-1), division (0 = own, n = kDivisions[n-1]),
//        level (0 = Std), polarity (0 = Std, 1 = bi, 2 = uni),
//        cv amount (0 = Std, n = n - 101 %)
//  56-63 source per output A..H (0 = LFO, see octopus::Source)
// Zero always means "default", so reserved bytes can be used later without
// breaking saved blocks.
FLASHMEM size_t AppOctopus::SaveAppData(util::StreamBufferWriter &stream_buffer) const {
  const uint8_t zero = 0;
  stream_buffer.Write(kStorageVersion);
  stream_buffer.Write(static_cast<int16_t>(rate_));
  stream_buffer.Write(static_cast<uint8_t>(cv_input_));
  stream_buffer.Write(static_cast<int8_t>(cv_atten_));
  stream_buffer.Write(static_cast<uint8_t>(hold_));
  stream_buffer.Write(static_cast<uint8_t>(drift_));
  stream_buffer.Write(static_cast<uint8_t>(drift_enabled_ ? 0 : 1));
  stream_buffer.Write(static_cast<uint8_t>(mode_));
  stream_buffer.Write(static_cast<uint8_t>(clock_src_));
  stream_buffer.Write(static_cast<uint8_t>(ppqn_));
  stream_buffer.Write(static_cast<uint8_t>(reset_src_ == 0 ? 1 : reset_src_ + 1));
  stream_buffer.Write(static_cast<uint8_t>(level_));
  stream_buffer.Write(static_cast<uint8_t>(unipolar_ ? 1 : 0));
  stream_buffer.Write(static_cast<uint8_t>(last_sync_mode_));
  stream_buffer.Write(zero);
  for (int o = 0; o < kNumOutputs; ++o) {
    const OutputSettings &s = out_[o];
    stream_buffer.Write(static_cast<uint8_t>(s.speed + 1));
    stream_buffer.Write(static_cast<uint8_t>(s.division + 1));
    stream_buffer.Write(static_cast<uint8_t>(s.level));
    stream_buffer.Write(static_cast<uint8_t>(s.polarity));
    stream_buffer.Write(static_cast<uint8_t>(s.cv_amount == kStd ? 0 : s.cv_amount + 101));
  }
  for (int o = 0; o < kNumOutputs; ++o) stream_buffer.Write(static_cast<uint8_t>(out_[o].source));
  return stream_buffer.written();
}

FLASHMEM size_t AppOctopus::RestoreAppData(util::StreamBufferReader &stream_buffer) {
  uint8_t version = 0;
  int16_t rate = 0;
  uint8_t cv_input = 0, hold = 0, drift = 0, drift_disabled = 0;
  uint8_t mode = 0, clock = 0, ppqn = 0, reset = 0, level = 0, polarity = 0, skip = 0;
  int8_t cv_atten = 0;
  uint8_t outs[kNumOutputs][5] = {};
  stream_buffer.Read(version);
  stream_buffer.Read(rate);
  stream_buffer.Read(cv_input);
  stream_buffer.Read(cv_atten);
  stream_buffer.Read(hold);
  stream_buffer.Read(drift);
  stream_buffer.Read(drift_disabled);
  stream_buffer.Read(mode);
  stream_buffer.Read(clock);
  stream_buffer.Read(ppqn);
  stream_buffer.Read(reset);
  stream_buffer.Read(level);
  stream_buffer.Read(polarity);
  uint8_t last_sync = 0;
  stream_buffer.Read(last_sync);
  stream_buffer.Read(skip);
  for (int o = 0; o < kNumOutputs; ++o) {
    for (int b = 0; b < 5; ++b) stream_buffer.Read(outs[o][b]);
  }
  uint8_t sources[kNumOutputs] = {};
  for (int o = 0; o < kNumOutputs; ++o) stream_buffer.Read(sources[o]);

  if (version != kStorageVersion) {
    SetDefaults();
    return stream_buffer.read();
  }

  rate_ = constrain(static_cast<int>(rate), kRateMin, kRateMax);
  cv_input_ = constrain(static_cast<int>(cv_input), 0, ADC_CHANNEL_COUNT);
  cv_atten_ = constrain(static_cast<int>(cv_atten), -100, 100);
  hold_ = constrain(static_cast<int>(hold), 0, kHoldMax);
  drift_ = constrain(static_cast<int>(drift), 0, 100);
  drift_enabled_ = (drift_disabled == 0);
  mode_ = constrain(static_cast<int>(mode), 0, kModeCount - 1);
  clock_src_ = constrain(static_cast<int>(clock), 0, kTrigInputs);
  ppqn_ = kDefaultPpqn;
  for (int i = 0; i < kOctopusPpqnCount; ++i) {
    if (kOctopusPpqnValues[i] == ppqn) ppqn_ = ppqn;
  }
  if (reset == 0) reset_src_ = kDefaultReset;
  else reset_src_ = constrain(static_cast<int>(reset) - 1, 0, kTrigInputs);
  level_ = (level == 0) ? kDefaultLevel : constrain(static_cast<int>(level), kLevelMin, kLevelMax);
  unipolar_ = (polarity == 1);
  last_sync_mode_ = (last_sync >= 1 && last_sync < kModeCount) ? last_sync : 1;

  for (int o = 0; o < kNumOutputs; ++o) {
    OutputSettings &s = out_[o];
    const uint8_t *b = outs[o];
    s.speed = (b[0] >= 1 && b[0] <= kNumOutputs) ? static_cast<int8_t>(b[0] - 1) : -1;
    s.division = (b[1] >= 1 && b[1] <= octopus::kNumDivisions) ? static_cast<int8_t>(b[1] - 1) : -1;
    s.level = (b[2] >= kLevelMin && b[2] <= kLevelMax) ? static_cast<int8_t>(b[2]) : 0;
    s.polarity = (b[3] <= 2) ? static_cast<int8_t>(b[3]) : 0;
    s.cv_amount = (b[4] >= 1 && b[4] <= 201) ? static_cast<int8_t>(b[4] - 101) : static_cast<int8_t>(kStd);
    if (s.speed == o) s.speed = -1; // own speed is Std
    s.source = (sources[o] < octopus::SRC_COUNT) ? static_cast<int8_t>(sources[o]) : 0;
  }
  return stream_buffer.read();
}

// ISR context: grab the raw trigger edges, run the app, then write the outputs
// straight to the hardware frame (after HS::frame.Send, so shared HS
// atten/slew don't apply). out_values_ is already in output order (A..H).
void AppOctopus::Process(OC::IOFrame *ioframe) {
  trig_edges_ = ioframe->digital_inputs.rising_edges;
  BaseController(ioframe);
  for (int ch = 0; ch < DAC_CHANNEL_COUNT && ch < kNumOutputs; ++ch) {
    ioframe->outputs.set_pitch_value(ch, out_values_[ch]);
  }
}

FLASHMEM void AppOctopus::HandleAppEvent(OC::AppEvent event) {
  if (event == OC::APP_EVENT_RESUME) Resume();
}

FLASHMEM void AppOctopus::Loop() { }

FLASHMEM void AppOctopus::GetIOConfig(OC::IOConfig &ioconfig) const {
  static const char * const kNames[kNumOutputs] = {
    "LFO A", "LFO B", "LFO C", "LFO D", "LFO E", "LFO F", "LFO G", "LFO H"
  };
  for (int ch = 0; ch < DAC_CHANNEL_COUNT && ch < kNumOutputs; ++ch) {
    ioconfig.outputs[ch].set(kNames[ch], OC::OUTPUT_MODE_PITCH);
  }
  if (cv_input_ > 0 && cv_input_ <= ADC_CHANNEL_COUNT) {
    ioconfig.cv[cv_input_ - 1].set("Rate");
  }
  if (reset_src_ > 0) ioconfig.digital_inputs[reset_src_ - 1].set("Reset");
  if (clock_src_ > 0) ioconfig.digital_inputs[clock_src_ - 1].set("Clock");
}

FLASHMEM void AppOctopus::DrawDebugInfo() const { }

// --- per-output settings -----------------------------------------------------

// Differs from the defaults (speed counts for the current mode only).
FLASHMEM bool AppOctopus::Customized(int o) const {
  const OutputSettings &s = out_[o];
  const bool speed = (mode_ == kModeFree) ? (s.speed >= 0) : (s.division >= 0);
  return speed || s.source || s.level || s.polarity || s.cv_amount != kStd;
}

// Turning to the default value makes the parameter Std again.
FLASHMEM void AppOctopus::ChangeOutputParam(int o, int param, int direction) {
  if (!direction) return;
  OutputSettings &s = out_[o];
  switch (param) {
    case PARAM_SPEED:
      if (mode_ == kModeFree) {
        const int cur = (s.speed >= 0) ? s.speed : o;
        const int next = constrain(cur + direction, 0, kNumOutputs - 1);
        s.speed = (next == o) ? -1 : static_cast<int8_t>(next);
      } else {
        const int own = octopus::DivisionIndex(octopus::kGrids[mode_ - 1][SlotOf(o)]);
        const int cur = (s.division >= 0) ? s.division : own;
        const int next = constrain(cur + direction, 0, octopus::kNumDivisions - 1);
        s.division = (next == own) ? -1 : static_cast<int8_t>(next);
      }
      break;
    case PARAM_SOURCE:
      s.source = static_cast<int8_t>(constrain(s.source + (direction > 0 ? 1 : -1), 0, octopus::SRC_COUNT - 1));
      break;
    case PARAM_LEVEL: {
      const int next = constrain(LevelOf(o) + direction, kLevelMin, kLevelMax);
      s.level = (next == level_) ? 0 : static_cast<int8_t>(next);
      break;
    }
    case PARAM_POLARITY: {
      const bool uni = direction > 0;
      s.polarity = (uni == unipolar_) ? 0 : (uni ? 2 : 1);
      break;
    }
    case PARAM_CV: {
      const int next = constrain(CvAmountOf(o) + direction, -100, 100);
      s.cv_amount = (next == cv_atten_) ? static_cast<int8_t>(kStd) : static_cast<int8_t>(next);
      break;
    }
    default: break;
  }
}

FLASHMEM void AppOctopus::ResetOutputParam(int o, int param) {
  OutputSettings &s = out_[o];
  switch (param) {
    case PARAM_SPEED:
      if (mode_ == kModeFree) s.speed = -1;
      else s.division = -1;
      break;
    case PARAM_SOURCE:   s.source = 0; break;
    case PARAM_LEVEL:    s.level = 0; break;
    case PARAM_POLARITY: s.polarity = 0; break;
    case PARAM_CV:       s.cv_amount = static_cast<int8_t>(kStd); break;
    default: break;
  }
}

// Value text of an output parameter (the default is marked with a dot when drawn).
FLASHMEM int AppOctopus::FormatOutputParam(char *buf, int o, int param) const {
  const OutputSettings &s = out_[o];
  char *p = buf;
  switch (param) {
    case PARAM_SPEED:
      if (mode_ == kModeFree) {
        // own speed: "13s"; another output's speed: its letter, "A 1m34s"
        const int src = (s.speed >= 0) ? s.speed : o;
        if (s.speed >= 0) { *p++ = static_cast<char>('A' + src); *p++ = ' '; }
        p += FormatRate(p, octopus::Engine::Frequency(SlotOf(src), rate_ * kPitchPerRateStep + cv_value_));
      } else {
        p += FormatRatio(p, RatioOf(o, mode_ - 1));
      }
      break;
    case PARAM_SOURCE:
      p = OctopusAppendStr(p, kOctopusSourceNames[s.source]);
      break;
    case PARAM_LEVEL:
      p = OctopusAppendUint(p, LevelOf(o), 1);
      *p++ = 'V';
      break;
    case PARAM_POLARITY:
      p = OctopusAppendStr(p, UnipolarOf(o) ? "Uni" : "Bi");
      break;
    case PARAM_CV:
      p = OctopusAppendPercent(p, CvAmountOf(o));
      break;
    default: break;
  }
  *p = '\0';
  return static_cast<int>(p - buf);
}

// Parameter follows the default (speed: for the current mode).
FLASHMEM bool AppOctopus::ParamIsStd(int o, int param) const {
  const OutputSettings &s = out_[o];
  switch (param) {
    case PARAM_SPEED:    return (mode_ == kModeFree) ? (s.speed < 0) : (s.division < 0);
    case PARAM_SOURCE:   return s.source == 0;
    case PARAM_LEVEL:    return s.level == 0;
    case PARAM_POLARITY: return s.polarity == 0;
    case PARAM_CV:       return s.cv_amount == kStd;
    default:             return true;
  }
}

// The default value of a parameter (shown with a dot in the header while the
// edited value differs from it). Returns the length.
FLASHMEM int AppOctopus::FormatDefaultParam(char *buf, int o, int param) const {
  char *p = buf;
  switch (param) {
    case PARAM_SPEED:
      if (mode_ == kModeFree) {
        p += FormatRate(p, octopus::Engine::Frequency(SlotOf(o), rate_ * kPitchPerRateStep + cv_value_));
      } else {
        p += FormatRatio(p, octopus::kGrids[mode_ - 1][SlotOf(o)]);
      }
      break;
    case PARAM_SOURCE:   p = OctopusAppendStr(p, kOctopusSourceNames[0]); break;
    case PARAM_LEVEL:    p = OctopusAppendUint(p, level_, 1); *p++ = 'V'; break;
    case PARAM_POLARITY: p = OctopusAppendStr(p, unipolar_ ? "Uni" : "Bi"); break;
    case PARAM_CV:       p = OctopusAppendPercent(p, cv_atten_); break;
    default: break;
  }
  *p = '\0';
  return static_cast<int>(p - buf);
}

// --- display -----------------------------------------------------------------

FLASHMEM void AppOctopus::DrawMenu() const { BaseView(); }

FLASHMEM void AppOctopus::View() const {
  if (setup_page_) DrawSetupPage();
  else DrawMainPage();

  if (clock_setup_) {
    ClockSetup_instance.View(); // overlay, like Calibr8or / Quadrants
  } else {
    DrawOverlay();
  }
}

// Internal clock state in the middle of the header (same icons as Quadrants).
FLASHMEM void AppOctopus::DrawClockState() const {
  if (clock_m.IsPaused()) {
    gfxIcon(60, 1, PAUSE_ICON);
  } else if (clock_m.IsRunning()) {
    gfxIcon(60, 1, clock_m.Cycle() ? METRO_L_ICON : METRO_R_ICON);
  }
}

// Quick-edit overlay (X/Y + encoders, Y button): label and value in a box,
// on two lines so long labels and "Std ..." values both fit.
FLASHMEM void AppOctopus::DrawOverlay() const {
  if (overlay_item_ < 0 || static_cast<int32_t>(millis() - overlay_until_) >= 0) return;
  graphics.clearRect(14, 21, 100, 22);
  gfxFrame(14, 21, 100, 22);
  char buf[16];
  int len;
  if (overlay_output_ >= 0) {
    // "C Polarity" / "Uni" (dot = default)
    char *p = buf;
    *p++ = static_cast<char>('A' + overlay_output_);
    *p++ = ' ';
    p = OctopusAppendStr(p, kOctopusParamLabels[overlay_param_]);
    *p = '\0';
    gfxPrint(18, 24, buf);
    len = FormatOutputParam(buf, overlay_output_, overlay_param_);
  } else {
    gfxPrint(18, 24, kOctopusSetupLabels[overlay_item_]);
    len = FormatSetting(buf, overlay_item_, *this);
  }
  const int x = 110 - 6 * len;
  gfxPrint(x, 33, buf);
  if (overlay_output_ >= 0 && ParamIsStd(overlay_output_, overlay_param_)) OctopusDrawDefaultDot(x, 33);
}

FLASHMEM void AppOctopus::DrawScreensaver() const {
  DrawBars();
}

FLASHMEM void AppOctopus::DrawMainPage() const {
  gfxHeader("Octopus");
  // header right: HOLD, the default value of the edited parameter with a dot
  // if the value differs from it ("• 13s", at most 6 chars + dot, x >= 86),
  // or the mode
  char buf[16];
  const char *label = kOctopusModeNames[mode_];
  bool show_default = false;
  if (holding_) {
    label = "HOLD";
  } else if (editing_ && !ParamIsStd(marked_, edit_param_)) {
    FormatDefaultParam(buf, marked_, edit_param_);
    label = buf;
    show_default = true;
  }
  int len = 0;
  while (label[len]) ++len;
  gfxPrint(128 - 6 * len, 1, label);
  if (show_default) OctopusDrawDefaultDot(128 - 6 * len, 1);
  DrawClockState();
  DrawBars();
  if (editing_) DrawEditInfo();
  else if (mode_ == kModeFree) DrawFreeInfo();
  else DrawSyncInfo();
}

// Bars show the actual output values A..H from left to right, scaled to each
// output's level (unipolar outputs only grow upwards from the center line).
// Below each bar: an arrow for the marked output (a short line once it timed
// out), a dot for customized ones.
// The bar being edited blinks (filled <-> outline) while it differs from the
// defaults; it stays visible, so its movement remains smooth.
FLASHMEM void AppOctopus::DrawBars() const {
  gfxDottedLine(0, kBarCenterY, 127, kBarCenterY, 3);
  const bool mark = MarkActive();
  const bool blink_phase = ((millis() / kBlinkMs) & 1) != 0;
  for (int o = 0; o < kNumOutputs; ++o) {
    const int x = o * kBarPitch + (kBarPitch - kBarWidth) / 2;
    const bool outline = editing_ && o == marked_ && blink_phase && Customized(o);
    const int amplitude = AmplitudeOf(o);
    const int h = (out_values_[o] * kBarHalfHeight) / amplitude;
    if (h > 0) {
      if (outline) gfxFrame(x, kBarCenterY - h, kBarWidth, h);
      else gfxRect(x, kBarCenterY - h, kBarWidth, h);
    } else if (h < 0) {
      if (outline) gfxFrame(x, kBarCenterY + 1, kBarWidth, -h);
      else gfxRect(x, kBarCenterY + 1, kBarWidth, -h);
    }
    gfxLine(x, kBarCenterY, x + kBarWidth - 1, kBarCenterY);

    const int cx = x + kBarWidth / 2;
    if (mark && o == marked_) {
      // small arrow pointing up, y 51..53
      gfxPixel(cx, 51);
      gfxLine(cx - 1, 52, cx + 1, 52);
      gfxLine(cx - 2, 53, cx + 2, 53);
    } else {
      // last selected output after the arrow timed out: a short line, so you
      // still see where you were (buttons act on the defaults again)
      if (o == marked_) gfxLine(cx - 2, 53, cx + 2, 53);
      if (Customized(o)) gfxRect(cx - 1, 52, 2, 2);
    }
  }
}

// FREE: slowest LFO cycle time on the left, fastest LFO frequency on the right
// (same order as the bars; default rate incl. CV, without drift), drift
// state in the middle.
// Widths: rates are at most 6 chars (x 1..37 and 91..127), "Drift" box x 47..80.
FLASHMEM void AppOctopus::DrawFreeInfo() const {
  char buf[16];
  const int32_t pitch = rate_ * kPitchPerRateStep + cv_value_;
  FormatRate(buf, octopus::Engine::Frequency(octopus::kNumLfos - 1, pitch));
  gfxPrint(1, 55, buf);
  const int len = FormatRate(buf, octopus::Engine::Frequency(0, pitch));
  gfxPrint(128 - 6 * len, 55, buf);

  gfxPrint(49, 55, "Drift");
  if (drift_enabled_) gfxInvert(47, 54, 34, 10);
}

// SYNC: tempo on the left, clock source in the middle with a clock symbol
// that flashes on each pulse, slowest division on the right.
FLASHMEM void AppOctopus::DrawSyncInfo() const {
  char buf[16];
  char *p = buf;
  if (sync_.running()) {
    p = OctopusAppendUint(p, static_cast<int>(sync_.Bpm() + 0.5f), 1);
    p = OctopusAppendStr(p, "bpm");
  } else {
    p = OctopusAppendStr(p, "--bpm");
  }
  *p = '\0';
  gfxPrint(1, 55, buf);

  p = buf;
  if (clock_src_ == 0) p = OctopusAppendStr(p, "INT");
  else { p = OctopusAppendStr(p, "TR"); p = OctopusAppendUint(p, clock_src_, 1); }
  *p = '\0';
  // text x 50..67 (3 chars), clock symbol x 70..77
  gfxPrint(50, 55, buf);
  if (beat_flash_) gfxIcon(70, 55, CLOCK_ICON);

  const int len = FormatRatio(buf, octopus::kGrids[mode_ - 1][octopus::kNumLfos - 1]);
  gfxPrint(128 - 6 * len, 55, buf);
}

// Editing: "C Speed" on the left, value on the right.
FLASHMEM void AppOctopus::DrawEditInfo() const {
  char buf[16];
  char *p = buf;
  *p++ = static_cast<char>('A' + marked_);
  *p++ = ' ';
  p = OctopusAppendStr(p, kOctopusParamLabels[edit_param_]);
  *p = '\0';
  gfxPrint(1, 55, buf);
  const int len = FormatOutputParam(buf, marked_, edit_param_);
  const int x = 128 - 6 * len;
  gfxPrint(x, 55, buf);
  if (ParamIsStd(marked_, edit_param_)) OctopusDrawDefaultDot(x, 55);
}

// Formats the value of a setup item into buf; returns the length.
FLASHMEM int AppOctopus::FormatSetting(char *buf, int item, const AppOctopus &app) {
  char *p = buf;
  switch (item) {
    case SETUP_CV_INPUT:
      if (app.cv_input_ == 0) p = OctopusAppendStr(p, "Off");
      else { p = OctopusAppendStr(p, "CV"); p = OctopusAppendUint(p, app.cv_input_, 1); }
      break;
    case SETUP_CV_ATTEN:
      p = OctopusAppendPercent(p, app.cv_atten_);
      break;
    case SETUP_HOLD:
      if (app.hold_ == 0) p = OctopusAppendStr(p, "Off");
      else {
        // hold_ * 0.5V -> "-X.YV"
        *p++ = '-';
        p = OctopusAppendUint(p, app.hold_ / 2, 1);
        *p++ = '.';
        *p++ = (app.hold_ & 1) ? '5' : '0';
        *p++ = 'V';
      }
      break;
    case SETUP_DRIFT:
      p = OctopusAppendUint(p, app.drift_, 1);
      *p++ = '%';
      break;
    case SETUP_CLOCK:
      if (app.clock_src_ == 0) p = OctopusAppendStr(p, "INT");
      else { p = OctopusAppendStr(p, "TR"); p = OctopusAppendUint(p, app.clock_src_, 1); }
      break;
    case SETUP_PPQN:
      if (app.clock_src_ == 0) p = OctopusAppendStr(p, "(INT)");
      else p = OctopusAppendUint(p, app.ppqn_, 1);
      break;
    case SETUP_RESET:
      if (app.reset_src_ == 0) p = OctopusAppendStr(p, "Off");
      else { p = OctopusAppendStr(p, "TR"); p = OctopusAppendUint(p, app.reset_src_, 1); }
      break;
    case SETUP_LEVEL:
      p = OctopusAppendUint(p, app.level_, 1);
      *p++ = 'V';
      break;
    case SETUP_POLARITY:
      p = OctopusAppendStr(p, app.unipolar_ ? "Uni" : "Bi");
      break;
    default: break;
  }
  *p = '\0';
  return static_cast<int>(p - buf);
}

FLASHMEM void AppOctopus::DrawSetupPage() const {
  gfxHeader("Octopus Defaults");
  // scroll so the cursor stays visible
  int first = setup_cursor_ - (kSetupRows - 1);
  if (first < 0) first = 0;
  if (first > kSetupPageItems - kSetupRows) first = kSetupPageItems - kSetupRows;

  char buf[12];
  for (int row = 0; row < kSetupRows; ++row) {
    const int item = first + row;
    const int y = 14 + row * 10;
    gfxPrint(1, y, kOctopusSetupLabels[item]);
    const int len = FormatSetting(buf, item, *this);
    gfxPrint(127 - 6 * len, y, buf);
    if (item == setup_cursor_) gfxInvert(0, y - 1, 128, 9);
  }

  // live view of the (attenuated) rate CV
  gfxPrint(1, 55, "CV ");
  gfxPrintVoltage(cv_value_);
  if (holding_) gfxPrint(128 - 6 * 4, 55, "HOLD");
}

// "x4", "/16", "3/2"; returns the length.
FLASHMEM int AppOctopus::FormatRatio(char *buf, octopus::Ratio r) {
  uint32_t num = r.num, den = r.den;
  uint32_t a = num, b = den;
  while (b) { const uint32_t t = a % b; a = b; b = t; } // gcd
  num /= a; den /= a;
  char *p = buf;
  if (den == 1) { *p++ = 'x'; p = OctopusAppendUint(p, static_cast<int>(num), 1); }
  else if (num == 1) { *p++ = '/'; p = OctopusAppendUint(p, static_cast<int>(den), 1); }
  else { p = OctopusAppendUint(p, static_cast<int>(num), 1); *p++ = '/'; p = OctopusAppendUint(p, static_cast<int>(den), 1); }
  *p = '\0';
  return static_cast<int>(p - buf);
}

// Hz from 1 Hz upwards, otherwise cycle time as "1.6s", "42s", "1m34s" or "26h40m".
// Writes at most 9 chars + terminator. Returns the length.
FLASHMEM int AppOctopus::FormatRate(char *buf, float hz) {
  char *p = buf;
  if (hz >= 1.0f) {
    const int tenths = static_cast<int>(hz * 10.0f + 0.5f);
    p = OctopusAppendUint(p, tenths / 10, 1);
    if (tenths < 1000) { *p++ = '.'; p = OctopusAppendUint(p, tenths % 10, 1); }
    p = OctopusAppendStr(p, "Hz");
  } else {
    const float seconds = (hz > 0.0f) ? 1.0f / hz : 0.0f;
    if (seconds < 10.0f) {
      const int tenths = static_cast<int>(seconds * 10.0f + 0.5f);
      p = OctopusAppendUint(p, tenths / 10, 1);
      *p++ = '.';
      p = OctopusAppendUint(p, tenths % 10, 1);
      p = OctopusAppendStr(p, "s");
    } else {
      const int s = static_cast<int>(seconds + 0.5f);
      if (s < 60) {
        p = OctopusAppendUint(p, s, 1);
        p = OctopusAppendStr(p, "s");
      } else if (s < 3600) {
        p = OctopusAppendUint(p, s / 60, 1);
        *p++ = 'm';
        p = OctopusAppendUint(p, s % 60, 2);
        p = OctopusAppendStr(p, "s");
      } else {
        const int m = s / 60;
        p = OctopusAppendUint(p, m / 60, 1);
        *p++ = 'h';
        p = OctopusAppendUint(p, m % 60, 2);
        p = OctopusAppendStr(p, "m");
      }
    }
  }
  *p = '\0';
  return static_cast<int>(p - buf);
}

// --- input -------------------------------------------------------------------

FLASHMEM void AppOctopus::ChangeSetting(int item, int direction) {
  switch (item) {
    case SETUP_CV_INPUT: cv_input_ = constrain(cv_input_ + direction, 0, ADC_CHANNEL_COUNT); break;
    case SETUP_CV_ATTEN: cv_atten_ = constrain(cv_atten_ + direction, -100, 100); break;
    case SETUP_HOLD:     hold_ = constrain(hold_ + direction, 0, kHoldMax); break;
    case SETUP_DRIFT:    drift_ = constrain(drift_ + direction, 0, 100); break;
    case SETUP_CLOCK:    clock_src_ = constrain(clock_src_ + direction, 0, kTrigInputs); break;
    case SETUP_PPQN: {
      int idx = 0;
      for (int i = 0; i < kOctopusPpqnCount; ++i) if (kOctopusPpqnValues[i] == ppqn_) idx = i;
      idx = constrain(idx + (direction > 0 ? 1 : (direction < 0 ? -1 : 0)), 0, kOctopusPpqnCount - 1);
      ppqn_ = kOctopusPpqnValues[idx];
      break;
    }
    case SETUP_RESET:    reset_src_ = constrain(reset_src_ + direction, 0, kTrigInputs); break;
    case SETUP_LEVEL:    level_ = constrain(level_ + direction, kLevelMin, kLevelMax); break;
    case SETUP_POLARITY:
      if (direction > 0) unipolar_ = true;
      else if (direction < 0) unipolar_ = false;
      break;
    default: break;
  }
}

// X + right / Y + left encoder: CV attenuverter / level of the selected output,
// or the default for all when no output is selected (like the Y button).
FLASHMEM void AppOctopus::QuickEdit(int item, int direction) {
  const int param = (item == SETUP_CV_ATTEN) ? PARAM_CV : (item == SETUP_LEVEL ? PARAM_LEVEL : -1);
  if (param >= 0 && MarkActive()) {
    ChangeOutputParam(marked_, param, direction);
    overlay_output_ = marked_;
    overlay_param_ = param;
    mark_until_ = millis() + kMarkMs; // keep the selection visible
  } else {
    ChangeSetting(item, direction);
    overlay_output_ = -1;
  }
  overlay_item_ = item;
  overlay_until_ = millis() + kOverlayMs;
}

// Y button: toggle the polarity of the selected output, or the default for all
// when no output is selected. Toggling back to the default makes it Std again.
FLASHMEM void AppOctopus::TogglePolarity() {
  if (MarkActive()) {
    const int o = marked_;
    const bool uni = !UnipolarOf(o);
    out_[o].polarity = (uni == unipolar_) ? 0 : (uni ? 2 : 1);
    overlay_output_ = o;
    overlay_param_ = PARAM_POLARITY;
    mark_until_ = millis() + kMarkMs; // keep the selection visible
  } else {
    unipolar_ = !unipolar_;
    overlay_output_ = -1;
  }
  overlay_item_ = SETUP_POLARITY;
  overlay_until_ = millis() + kOverlayMs;
}

FLASHMEM void AppOctopus::HandleButtonEvent(const UI::Event &event) {
  const bool ab = (event.control == OC::CONTROL_BUTTON_A || event.control == OC::CONTROL_BUTTON_B);
  const bool xy = (event.control == OC::CONTROL_BUTTON_X || event.control == OC::CONTROL_BUTTON_Y);

  if (UI::EVENT_BUTTON_DOWN == event.type) {
    // A + B pressed together: internal clock setup (as in Calibr8or)
    if (ab && event.mask == (OC::CONTROL_BUTTON_A | OC::CONTROL_BUTTON_B)) {
      clock_setup_ = true;
      editing_ = false;
      mark_until_ = millis(); // hide the arrow, remember the output
      OC::ui.SetButtonIgnoreMask(); // ignore the releases
      return;
    }
    // X + Y pressed together: setup page (defaults) on/off
    if (xy && event.mask == (OC::CONTROL_BUTTON_X | OC::CONTROL_BUTTON_Y)) {
      setup_page_ = !setup_page_;
      editing_ = false;
      mark_until_ = millis(); // hide the arrow, remember the output
      OC::ui.SetButtonIgnoreMask();
      return;
    }
    // encoder pushes go to the clock setup while it is open (on press, like Calibr8or)
    if (clock_setup_ && (event.control == OC::CONTROL_BUTTON_L || event.control == OC::CONTROL_BUTTON_R)) {
      ClockSetup_instance.OnButtonPress();
    }
    return;
  }

  if (UI::EVENT_BUTTON_PRESS != event.type && UI::EVENT_BUTTON_LONG_RELEASE != event.type) return;

  // Z acts on release, short or long (as in Quadrants)
  if (OC::CONTROL_BUTTON_Z == event.control) {
    HS::ToggleClockRun();
    return;
  }
  if (UI::EVENT_BUTTON_PRESS != event.type) return;

  if (clock_setup_) {
    // a single A or B closes the clock setup; encoder pushes were handled on press
    if (ab) clock_setup_ = false;
    return;
  }

  // A: reset (handled in the ISR), B: latching hold
  if (OC::CONTROL_BUTTON_A == event.control) {
    reset_request_ = true;
    return;
  }
  if (OC::CONTROL_BUTTON_B == event.control) {
    hold_latched_ = !hold_latched_;
    return;
  }
  // Y: polarity of the selected output, or of all (default)
  if (OC::CONTROL_BUTTON_Y == event.control) {
    TogglePolarity();
    return;
  }

  if (setup_page_) {
    if (OC::CONTROL_BUTTON_R == event.control) setup_page_ = false;
    return;
  }

  if (editing_) {
    if (OC::CONTROL_BUTTON_R == event.control) {        // done, the output stays selected
      editing_ = false;
      mark_until_ = millis() + kMarkMs;
    } else if (OC::CONTROL_BUTTON_L == event.control) { // parameter back to the default
      ResetOutputParam(marked_, edit_param_);
    } else if (OC::CONTROL_BUTTON_X == event.control) { // whole output back to the defaults
      out_[marked_] = OutputSettings();
    }
    return;
  }

  // X: FREE <-> last used SYNC grid
  if (OC::CONTROL_BUTTON_X == event.control) {
    if (mode_ == kModeFree) {
      mode_ = last_sync_mode_;
    } else {
      last_sync_mode_ = mode_;
      mode_ = kModeFree;
    }
    return;
  }

  if (OC::CONTROL_BUTTON_R == event.control) {
    if (MarkActive()) {
      editing_ = true;
      edit_param_ = PARAM_SPEED;
    }
  } else if (OC::CONTROL_BUTTON_L == event.control && mode_ == kModeFree) {
    drift_enabled_ = !drift_enabled_;
  }
}

FLASHMEM void AppOctopus::HandleEncoderEvent(const UI::Event &event) {
  const bool left = (OC::CONTROL_ENCODER_L == event.control);
  const int dir = (event.value > 0) ? 1 : (event.value < 0 ? -1 : 0);

  // turning with A held (mode, or by accident) must not reset on A's release
  if (event.mask & OC::CONTROL_BUTTON_A) OC::ui.SetButtonIgnoreMask();

  if (clock_setup_) {
    if (left) ClockSetup_instance.OnLeftEncoderMove(event.value);
    else ClockSetup_instance.OnEncoderMove(event.value);
    return;
  }

  // X + left / right encoder: default drift amount / CV attenuverter
  // (CV attenuverter and level apply to the selected output, see QuickEdit)
  if (event.mask & OC::CONTROL_BUTTON_X) {
    QuickEdit(left ? SETUP_DRIFT : SETUP_CV_ATTEN, event.value);
    OC::ui.SetButtonIgnoreMask(); // X's release must not switch the mode
    return;
  }
  // Y + left encoder: output level (Y + right encoder: free).
  // Turning with Y held must not toggle the polarity on release.
  if (event.mask & OC::CONTROL_BUTTON_Y) {
    if (left) QuickEdit(SETUP_LEVEL, event.value);
    OC::ui.SetButtonIgnoreMask();
    return;
  }

  if (setup_page_) {
    if (left) setup_cursor_ = constrain(setup_cursor_ + event.value, 0, kSetupPageItems - 1);
    else ChangeSetting(setup_cursor_, event.value);
    return;
  }

  if (editing_) {
    if (left) edit_param_ = constrain(edit_param_ + dir, 0, kEditParams - 1);
    else ChangeOutputParam(marked_, edit_param_, event.value);
    return;
  }

  // A + right encoder: mode (one step per detent, also when accelerated).
  // The release of A must not trigger a reset.
  if (!left && (event.mask & OC::CONTROL_BUTTON_A)) {
    mode_ = constrain(mode_ + dir, 0, kModeCount - 1);
    if (mode_ != kModeFree) last_sync_mode_ = mode_;
    OC::ui.SetButtonIgnoreMask();
    return;
  }

  if (left) {
    if (mode_ == kModeFree) rate_ = constrain(rate_ + event.value, kRateMin, kRateMax);
  } else {
    // right encoder: select (mark) an output; the arrow times out, but the
    // first step afterwards shows it again at the last selected output
    if (MarkActive()) marked_ = constrain(marked_ + dir, 0, kNumOutputs - 1);
    else if (marked_ < 0) marked_ = (dir > 0) ? 0 : kNumOutputs - 1;
    mark_until_ = millis() + kMarkMs;
  }
}
