// Copyright (c) 2020, Logarhythm (TB-3PO rhythm rules)
// 3PO Drums: derived from the TB-3PO applet's gate/slide generator.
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

// 3PO Drums: two seeded random trigger lines, using TB-3PO's rhythm rules
// (density-weighted gates + 303-style "tied" slide steps), for fills.
// Digital 1: Clock   Digital 2: Reset (new seed if unlocked)
// CV 1: Density A    CV 2: Density B
// Out A / Out B: triggers (two independent patterns from one seed)

#define TD_MAX_STEPS 32

class TB3PODrums : public HemisphereApplet {
public:
  enum TDCursor {
    LOCK_SEED, DIGIT1, DIGIT2, DIGIT3, DIGIT4,
    DENS_A, DENS_B, LENGTH, TIES,
    MAX_CURSOR = TIES
  };

  const char* applet_name() { return "3PO Drums"; }
  const uint8_t* applet_icon() { return PhzIcons::tb3P0; }

  void Start();

  void Reset() {
    if (!lock_seed) reseed();
    step = 0;
    reset_flag = true;
    held[0] = held[1] = false;
  }

  void Controller() {
    if (Clock(1)) Reset();

    for (int v = 0; v < 2; v++) {
      dens_cv[v] = Proportion(DetentedIn(v), HEMISPHERE_MAX_INPUT_CV, 15);
      const uint8_t d = constrain(dens_enc[v] + dens_cv[v], 0, 14);
      if (d != density[v]) {
        density[v] = d;
        dirty = true;
      }
    }

    if (Clock(0)) {
      if (dirty) regenerate(); // only on a clock so patterns never change mid-step

      const int prev = step;
      if (!reset_flag && !Gate(1)) step = (step + 1 >= num_steps) ? 0 : step + 1;
      reset_flag = false;

      for (int v = 0; v < 2; v++) {
        // Same rule as TB-3PO's gate: a step sounds if gated, or if the previous step slid
        const bool prev_slid = ties && td_bit(slides[v], prev);
        const bool sounds = td_bit(gates[v], step) || prev_slid;
        // A slid step holds the gate high into the next step, so that next hit is "tied" (no new edge)
        if (sounds && !held[v]) ClockOut(v);
        held[v] = ties && sounds && td_bit(slides[v], step);
        fired[v] = sounds;
      }
    }
  }

  void View();

  void OnButtonPress() override;

  void AuxButton();

  void OnEncoderMove(int direction);

  uint64_t OnDataRequest();

  void OnDataReceive(uint64_t data);

protected:
  void SetHelp();

private:
  int cursor = 0;

  int lock_seed = 0;
  bool ties = true;
  uint16_t seed = 0;
  uint8_t num_steps = 16;
  int dens_enc[2] = {10, 9};
  int dens_cv[2] = {0, 0};
  uint8_t density[2] = {10, 9};
  bool dirty = false;

  uint8_t step = 0;
  bool reset_flag = false;
  bool held[2] = {false, false};
  bool fired[2] = {false, false};

  uint32_t gates[2] = {0, 0};
  uint32_t slides[2] = {0, 0};

  static bool td_bit(uint32_t field, int n) { return (field >> n) & 1; }

  bool rand_bit(int prob) { return (int)random(100) < prob; }

  void reseed() {
    randomSeed(micros());
    seed = random(0, 65535);
    dirty = true;
  }

  // Same generator as TB-3PO's apply_density(): the random stream does not depend on density,
  // only the gate threshold does. So with a locked seed, raising density only ADDS hits.
  void regenerate() {
    for (int v = 0; v < 2; v++) {
      randomSeed(((uint32_t)seed << 1) + v * 0x9E37 + 1); // each voice gets its own stream
      const int on_off = abs((int)density[v] - 7);
      const int prob = 10 + on_off * 14;
      uint32_t g = 0, s = 0;
      uint8_t last_slide = 0;
      for (int i = 0; i < TD_MAX_STEPS; i++) {
        const bool gate = rand_bit(prob);
        last_slide = rand_bit(last_slide ? 10 : 18);
        g |= (uint32_t)gate << i;
        s |= (uint32_t)last_slide << i;
      }
      gates[v] = g;
      slides[v] = s;
    }
    randomSeed(micros()); // restore true random
    dirty = false;
  }

  void DrawRow(int v, int y0);

  void DrawGraphics();
};

// Rarely-run code lives in flash to conserve RAM1 (see Boilerplate.h)
FLASHMEM void TB3PODrums::Start() {
  lock_seed = 0;
  ties = true;
  num_steps = 16;
  dens_enc[0] = 10; // 0..14, treated as -7..+7
  dens_enc[1] = 9;
  held[0] = held[1] = false;
  Reset();
  regenerate();
}

FLASHMEM void TB3PODrums::View() { DrawGraphics(); }

FLASHMEM void TB3PODrums::OnButtonPress() {
  if (cursor == TIES) ties = !ties;
  else CursorToggle();
}

FLASHMEM void TB3PODrums::AuxButton() {
  if (cursor == LOCK_SEED) Reset();
  CancelEdit();
}

FLASHMEM void TB3PODrums::OnEncoderMove(int direction) {
  if (!EditMode()) {
    MoveCursor(cursor, direction, MAX_CURSOR);
    if (!lock_seed && cursor == DIGIT1) cursor = DENS_A;
    if (!lock_seed && cursor == DIGIT4) cursor = LOCK_SEED;
    return;
  }

  switch (cursor) {
  case LOCK_SEED:
    lock_seed += direction;
    if (lock_seed > 1 || lock_seed < 0) Reset();
    lock_seed = constrain(lock_seed, 0, 1);
    break;
  case DIGIT1: case DIGIT2: case DIGIT3: case DIGIT4: {
    const int shift_amt = (4 - cursor) * 4;
    int nib = (seed >> shift_amt) & 0xf;
    nib = constrain(nib + direction, 0, 0xF);
    seed = (seed & ~(0xF << shift_amt)) | (nib << shift_amt);
    dirty = true;
    break;
  }
  case DENS_A:
    dens_enc[0] = constrain(dens_enc[0] + direction, 0, 14);
    break;
  case DENS_B:
    dens_enc[1] = constrain(dens_enc[1] + direction, 0, 14);
    break;
  case LENGTH:
    num_steps = constrain(num_steps + direction, 1, TD_MAX_STEPS);
    break;
  case TIES:
    ties = !ties;
    break;
  }
}

FLASHMEM uint64_t TB3PODrums::OnDataRequest() {
  uint64_t data = 0;
  Pack(data, PackLocation { 0, 1 }, lock_seed);
  Pack(data, PackLocation { 1, 1 }, ties);
  Pack(data, PackLocation { 12, 4 }, dens_enc[0]);
  Pack(data, PackLocation { 16, 16 }, seed);
  Pack(data, PackLocation { 40, 5 }, num_steps - 1);
  Pack(data, PackLocation { 48, 4 }, dens_enc[1]);
  return data;
}

FLASHMEM void TB3PODrums::OnDataReceive(uint64_t data) {
  lock_seed = Unpack(data, PackLocation { 0, 1 });
  ties = Unpack(data, PackLocation { 1, 1 });
  dens_enc[0] = constrain((int)Unpack(data, PackLocation { 12, 4 }), 0, 14);
  seed = Unpack(data, PackLocation { 16, 16 });
  num_steps = Unpack(data, PackLocation { 40, 5 }) + 1;
  dens_enc[1] = constrain((int)Unpack(data, PackLocation { 48, 4 }), 0, 14);
  density[0] = dens_enc[0];
  density[1] = dens_enc[1];
  regenerate();
  step = 0;
  reset_flag = true;
}

FLASHMEM void TB3PODrums::SetHelp() {
  //                    "-------" <-- Label size guide
  help[HELP_DIGITAL1] = "Clock";
  help[HELP_DIGITAL2] = "Regen";
  help[HELP_CV1]      = "Dens A";
  help[HELP_CV2]      = "Dens B";
  help[HELP_OUT1]     = "Trig A";
  help[HELP_OUT2]     = "Trig B";
  help[HELP_EXTRA1]   = "";
  help[HELP_EXTRA2]   = "Ties: 303 slide gaps";
}

FLASHMEM __attribute__((noinline)) void TB3PODrums::DrawRow(int v, int y0) {
  for (int i = 0; i < num_steps; i++) {
    const int x = 1 + (i % 16) * 4;
    const int y = y0 + (i / 16) * 4;
    if (td_bit(gates[v], i)) gfxRect(x, y, 3, 3);
    else gfxPixel(x + 1, y + 1);
    if (i == step) gfxFrame(x - 1, y - 1, 5, 5);
  }
}

FLASHMEM __attribute__((noinline)) void TB3PODrums::DrawGraphics() {
  gfxIcon(4, 14, FAVORITE_ICON);
  gfxIcon(15, 14, lock_seed ? LOCK_ICON : RANDOM_ICON);

  gfxPos(25, 14);
  for (int i = 3; i >= 0; --i) {
    const int nib = (seed >> (i * 4)) & 0xF;
    if (nib <= 9) gfxPrint(nib);
    else {
      char sz[2] = { char('a' + nib - 10), 0 };
      gfxPrint(static_cast<const char*>(sz));
    }
  }

  // Densities, shown as -7..+7 magnitude like TB-3PO
  gfxPrint(1, 24, "A");
  if (density[0] < 7) gfxPrint(9, 24, "-");
  gfxPrint(15, 24, abs((int)density[0] - 7));
  gfxPrint(33, 24, "B");
  if (density[1] < 7) gfxPrint(41, 24, "-");
  gfxPrint(47, 24, abs((int)density[1] - 7));

  DrawRow(0, 35);
  DrawRow(1, 45);

  gfxPrint(1, 55, num_steps);
  gfxPrint(" steps");
  if (ties) gfxPrint(52, 55, "T");

  switch (cursor) {
  case LOCK_SEED: gfxCursor(14, 22, lock_seed ? 11 : 36, "Seed"); break;
  case DIGIT1: case DIGIT2: case DIGIT3: case DIGIT4:
    gfxCursor(25 + 6 * (cursor - 1), 22, 7); break;
  case DENS_A:
  case DENS_B: gfxCursor(1 + (cursor-DENS_A)*32, 32, 26, "Density"); break;
  case LENGTH: gfxCursor(1, 63, 13, "Length"); break;
  case TIES:   gfxCursor(52, 63, 7); break;
  }
}
