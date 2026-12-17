// Copyright (c) 2026, slicetwo/Zelikovich
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

/*
 * Pebbles -- a small random sampler inspired by Mutable Instruments Marbles.
 *
 *   Clock in (TR1) -> advance the loop, maybe draw new random values
 *   TR2 (gate)     -> Deja Vu lock: while high, the loop is frozen
 *   CV1            -> Spread modulation
 *   CV2            -> Deja Vu modulation
 *   Out A          -> X: random voltage (spread / bias / steps)
 *   Out B          -> T: Bernoulli trigger (fires with probability T%)
 *
 * Like Marbles, the loop stores *raw* random numbers and the X/T controls are
 * applied on playback, so turning Spread/Bias/Steps/T% reshapes a locked loop.
 *
 * Deja Vu: 0 = always new values, 100 = loop fully locked. In between, each
 * step has a (100 - DejaVu)% chance of being replaced by a fresh value.
 *
 * Steps: 0..49 = slewed (lower = smoother), 50 = raw, 51..100 = quantized
 * to the chosen scale/root.
 */

class Pebbles : public HemisphereApplet {
  APPLET_INTERFACE(Pebbles, "Pebbles", RANDOM_ICON);

  enum PebblesCursor {
    SPREAD, BIAS, STEPS, DEJAVU,   // page 1: X + Deja Vu
    LENGTH, T_PROB, RANGE, X_CLK,  // page 2: loop + T
    SCALE, ROOT,                   // page 3: quantizer

    CURSOR_LAST = ROOT
  };

  static constexpr int MAX_LENGTH = 16;

private:
  int cursor;

  // --- Saved parameters
  int8_t spread;    // 0..100, 50 = uniform
  int8_t bias;      // 0..100, 50 = centred
  int8_t steps;     // 0..100, see header comment
  int8_t dejavu;    // 0..100
  int8_t length;    // 1..16
  int8_t t_prob;    // 0..100
  int8_t range;     // 1..5 octaves
  bool x_clk_t;     // false: X updates on every clock; true: only when T fires

  // --- Runtime state (not saved)
  uint16_t x_loop[MAX_LENGTH]; // raw uniform random values
  uint8_t t_loop[MAX_LENGTH];  // raw uniform random values for T
  int step;
  int x_target;                // CV the output is moving to
  int32_t x_current;           // slewed output, 16.16 fixed point
  int spread_mod;              // spread incl. CV, for display/playback
  int dejavu_mod;              // dejavu incl. CV / lock gate
  bool locked;

  // Maps a raw 16-bit random number to 0.0..1.0 using spread & bias.
  // Spread < 50 bunches values around the bias point, 50 is uniform,
  // > 50 pushes them toward the extremes.
  float Shape(uint16_t raw, int spr) const {
    float v = (raw / 32767.5f) - 1.0f;                 // -1..1
    float p = exp2f((50 - spr) * 0.16f);               // 16 .. 1 .. 1/16
    float x = copysignf(powf(fabsf(v), p), v);         // -1..1, shaped
    float c = bias * 0.01f;
    return (x < 0) ? c + x * c : c + x * (1.0f - c);   // 0..1, skewed by bias
  }

  bool TFires(int s) const {
    return t_loop[s] < (t_prob * 256 / 100) + (t_prob == 100);
  }

  void Reseed(int s) {
    x_loop[s] = random(0, 0x10000);
    t_loop[s] = random(0, 0x100);
  }

  void DrawParam(int row, const char* label, int value, PebblesCursor c, const char* help) {
    int y = 14 + row * 10;
    gfxPrint(1, y, label);
    gfxPrint(40 + pad(100, value), y, value);
    if (cursor == c) gfxCursor(40, y + 8, 19, help);
  }

  void DrawLoop();
};

// ---------------------------------------------------------------------------

FLASHMEM void Pebbles::Start() {
  cursor = 0;
  spread = 50;
  bias = 50;
  steps = 75;
  dejavu = 0;
  length = 8;
  t_prob = 50;
  range = 2;
  x_clk_t = false;

  step = 0;
  x_target = 0;
  x_current = 0;
  locked = false;
  for (int i = 0; i < MAX_LENGTH; ++i) Reseed(i);
}

void Pebbles::Controller() {
  // CV modulation
  spread_mod = constrain(spread + Proportion(DetentedIn(0), HEMISPHERE_MAX_INPUT_CV, 100), 0, 100);
  locked = Gate(1);
  dejavu_mod = locked ? 100
             : constrain(dejavu + Proportion(DetentedIn(1), HEMISPHERE_MAX_INPUT_CV, 100), 0, 100);

  if (Clock(0)) {
    step = (step + 1) % length;

    // Deja Vu: maybe replace this step with fresh randomness
    if (random(0, 100) >= dejavu_mod) Reseed(step);

    // T: Bernoulli trigger
    bool fire = TFires(step);
    if (fire) ClockOut(1);

    // X: new voltage
    if (!x_clk_t || fire) {
      int cv = Shape(x_loop[step], spread_mod) * (range * ONE_OCTAVE);
      if (steps > 50) cv = Quantize(0, cv, GetRootNote(0));
      x_target = cv;
    }
  }

  // Steps < 50: one-pole slew toward the target (16.16 fixed point)
  int32_t target_fp = x_target << 16;
  if (steps < 50) {
    // coefficient from 16/65536 (~0.25 s) up to 4096/65536 (~1 ms)
    int64_t k = 16 << (steps / 6);
    x_current += (int32_t)(((int64_t)(target_fp - x_current) * k) >> 16);
  } else {
    x_current = target_fp;
  }

  Out(0, x_current >> 16);
}

FLASHMEM void Pebbles::DrawLoop() {
  // 16 columns, 4px each: bar height = X value, dot on top = T fires
  for (int i = 0; i < MAX_LENGTH; ++i) {
    int x = i * 4;
    if (i >= length) {
      gfxPixel(x + 1, 62);
      continue;
    }
    int h = 1 + (int)(Shape(x_loop[i], spread_mod) * 7.0f);  // 1..8
    if (i == step) gfxRect(x, 63 - h, 3, h);
    else gfxFrame(x, 63 - h, 3, h);
    if (TFires(i)) gfxPixel(x + 1, 53);
  }
}

FLASHMEM void Pebbles::View() {
  int page = cursor / 4;

  if (page == 0) {
    DrawParam(0, "Sprd", spread, SPREAD, "Spread");
    DrawParam(1, "Bias", bias, BIAS, "Bias");
    DrawParam(2, steps < 50 ? "Smth" : (steps > 50 ? "Qnt" : "Raw"), steps, STEPS, "Steps");
    DrawParam(3, locked ? "DjVu*" : "DjVu", dejavu, DEJAVU, "Deja Vu");
  } else if (page == 1) {
    DrawParam(0, "Len", length, LENGTH, "Loop length");
    DrawParam(1, "T %", t_prob, T_PROB, "T probability");
    DrawParam(2, "Oct", range, RANGE, "X range");
    gfxPrint(1, 44, "XClk");
    gfxPrint(46, 44, x_clk_t ? "T" : "All");
    if (cursor == X_CLK) gfxCursor(40, 52, 19, "X clock source");
  } else {
    gfxIcon(1, 14, SCALE_ICON);
    gfxPrint(10, 15, OC::scale_names_short[GetScale(0)]);
    if (cursor == SCALE) gfxCursor(10, 23, 30, "Scale");
    gfxPrint(1, 25, "Root");
    gfxPrint(40, 25, OC::Strings::note_names_unpadded[GetRootNote(0)]);
    if (cursor == ROOT) gfxCursor(40, 33, 13, "Root");
    gfxPrint(1, 37, steps > 50 ? "(Qnt on)" : "(Qnt off)");
  }

  DrawLoop();
}

FLASHMEM void Pebbles::OnEncoderMove(int direction) {
  if (!EditMode()) {
    MoveCursor(cursor, direction, CURSOR_LAST);
    return;
  }

  switch (cursor) {
    case SPREAD: spread = constrain(spread + direction, 0, 100); break;
    case BIAS:   bias   = constrain(bias + direction, 0, 100); break;
    case STEPS:  steps  = constrain(steps + direction, 0, 100); break;
    case DEJAVU: dejavu = constrain(dejavu + direction, 0, 100); break;
    case LENGTH: length = constrain(length + direction, 1, MAX_LENGTH); break;
    case T_PROB: t_prob = constrain(t_prob + direction, 0, 100); break;
    case RANGE:  range  = constrain(range + direction, 1, 5); break;
    case X_CLK:  x_clk_t = !x_clk_t; break;
    case SCALE:  NudgeScale(0, direction); break;
    case ROOT:   SetRootNote(0, constrain(GetRootNote(0) + direction, 0, 11)); break;
  }
}

uint64_t Pebbles::OnDataRequest() {
  uint64_t data = 0;
  Pack(data, PackLocation{0, 7},  spread);
  Pack(data, PackLocation{7, 7},  bias);
  Pack(data, PackLocation{14, 7}, steps);
  Pack(data, PackLocation{21, 7}, dejavu);
  Pack(data, PackLocation{28, 4}, length - 1);
  Pack(data, PackLocation{32, 7}, t_prob);
  Pack(data, PackLocation{39, 3}, range - 1);
  Pack(data, PackLocation{42, 1}, x_clk_t);
  Pack(data, PackLocation{43, 8}, GetScale(0));
  Pack(data, PackLocation{51, 4}, GetRootNote(0));
  return data;
}

void Pebbles::OnDataReceive(uint64_t data) {
  spread  = constrain((int)Unpack(data, PackLocation{0, 7}), 0, 100);
  bias    = constrain((int)Unpack(data, PackLocation{7, 7}), 0, 100);
  steps   = constrain((int)Unpack(data, PackLocation{14, 7}), 0, 100);
  dejavu  = constrain((int)Unpack(data, PackLocation{21, 7}), 0, 100);
  length  = Unpack(data, PackLocation{28, 4}) + 1;
  t_prob  = constrain((int)Unpack(data, PackLocation{32, 7}), 0, 100);
  range   = constrain((int)Unpack(data, PackLocation{39, 3}) + 1, 1, 5);
  x_clk_t = Unpack(data, PackLocation{42, 1});
  SetScale(0, Unpack(data, PackLocation{43, 8}));
  SetRootNote(0, Unpack(data, PackLocation{51, 4}));
}

void Pebbles::SetHelp() {
  //                    "-------" <-- Label size guide
  help[HELP_DIGITAL1] = "Clock";
  help[HELP_DIGITAL2] = "Lock";
  help[HELP_CV1]      = "Spread";
  help[HELP_CV2]      = "Deja Vu";
  help[HELP_OUT1]     = "X";
  help[HELP_OUT2]     = "T";
  help[HELP_EXTRA1]   = "Steps<50 slew >50 qnt";
  help[HELP_EXTRA2]   = "DjVu 100 = locked";
  //                    "---------------------" <-- Extra text size guide
}
