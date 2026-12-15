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
// Digital 1: Clock   Digital 2: set on page 2 - Reset (new seed if unlocked, holds while high),
//   Fill (density boost while high), Roll A+B (new seeds on each trigger), Roll B (new seed for B only)
// CV 1: Density A    CV 2: Density B
// Out A / Out B: triggers (two patterns; A has its own seed, B follows A or has its own seed)
// Each line can lock its seed or re-roll it every 1/2/4/8 loops of its own line (page 2).

#define TD_MAX_STEPS 32

class TB3PODrums : public HemisphereApplet {
public:
  enum TDCursor {
    LOCK_SEED, DIGIT1, DIGIT2, DIGIT3, DIGIT4,
    DENS_A, DENS_B, LEN_A, LEN_B, TIES,
    OPT_ROLL_A, OPT_ROLL_B, OPT_D2, OPT_FILL,   // page 2
    MAX_CURSOR = OPT_FILL
  };
  enum TDD2 { D2_RESET, D2_FILL, D2_ROLL_AB, D2_ROLL_B, D2_LAST = D2_ROLL_B };
  // B roll modes: 0 = follows A's seed, 1 = own seed, locked, 2..5 = own seed, new one every 1/2/4/8 loops of B
  enum TDBMode { B_AS_A, B_LOCK, B_LAST = 5 };

  const char* applet_name() { return "3PO Drums"; }
  const uint8_t* applet_icon() { return PhzIcons::tb3P0; }

  void Start();

  void Reset() {
    if (!lock_seed) reseed();
    if (b_mode >= 2) reseed_b(); // B with its own rolling seed
    step[0] = step[1] = 0;
    loops = loops_b = 0;
    reset_flag = true;
    held[0] = held[1] = false;
  }

  void Controller() {
    if (Clock(1)) {
      if (d2_mode == D2_RESET) Reset();
      else if (d2_mode == D2_ROLL_AB) RollAB();
      else if (d2_mode == D2_ROLL_B) RollB();
    }
    const bool fill_on = (d2_mode == D2_FILL) && Gate(1);

    for (int v = 0; v < 2; v++) {
      dens_cv[v] = Proportion(DetentedIn(v), HEMISPHERE_MAX_INPUT_CV, 15);
      int d = constrain(dens_enc[v] + dens_cv[v], 0, 14);
      if (fill_on) d = d >= 7 ? min(14, d + kFill[fill_idx]) : max(0, d - kFill[fill_idx]);
      if (d != density[v]) {
        density[v] = d;
        dirty = true;
      }
    }

    if (Clock(0)) {
      if (dirty) regenerate(); // only on a clock so patterns never change mid-step

      int prev[2] = {step[0], step[1]};
      bool wrapped[2] = {false, false};
      bool advanced = false;
      if (!reset_flag && !(d2_mode == D2_RESET && Gate(1))) { // Reset mode: pattern holds while D2 is high
        advanced = true;
        for (int v = 0; v < 2; v++) {
          step[v] = (step[v] + 1 >= num_steps[v]) ? 0 : step[v] + 1;
          wrapped[v] = (step[v] == 0);
        }
      }
      reset_flag = false;

      // Each line rolls by its own loops. A counts the longer line only while B follows A's seed.
      if (advanced) {
        bool rolled = false;
        if (wrapped[b_mode == B_AS_A ? LongVoice() : 0] && !lock_seed && ROLL_VALS[roll_idx] && ++loops >= ROLL_VALS[roll_idx]) {
          loops = 0;
          reseed();
          rolled = true;
        }
        if (wrapped[1] && b_mode >= 2 && ++loops_b >= ROLL_VALS[b_mode - 1]) {
          loops_b = 0;
          reseed_b();
          rolled = true;
        }
        if (rolled) regenerate();
      }

      for (int v = 0; v < 2; v++) {
        // Same rule as TB-3PO's gate: a step sounds if gated, or if the previous step slid
        const bool prev_slid = ties && td_bit(slides[v], prev[v]);
        const bool sounds = td_bit(gates[v], step[v]) || prev_slid;
        // A slid step holds the gate high into the next step, so that next hit is "tied" (no new edge)
        if (sounds && !held[v]) ClockOut(v);
        held[v] = ties && sounds && td_bit(slides[v], step[v]);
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
  uint8_t num_steps[2] = {16, 16};
  uint8_t roll_idx = 1;  // index into ROLL_VALS (1..4): loops between new seeds when unlocked
  uint8_t loops = 0;
  uint8_t loops_b = 0;
  uint16_t seed_b = 0;   // B's own seed (used unless b_mode == B_AS_A)
  uint8_t b_mode = B_AS_A;
  uint8_t d2_mode = D2_RESET;
  uint8_t fill_idx = 2;  // index into kFill
  static constexpr uint8_t ROLL_VALS[5] = {0, 1, 2, 4, 8};
  static constexpr uint8_t kFill[4] = {2, 3, 4, 6}; // density steps added by Fill
  int dens_enc[2] = {10, 9};
  int dens_cv[2] = {0, 0};
  uint8_t density[2] = {10, 9};
  bool dirty = false;

  uint8_t step[2] = {0, 0};
  bool reset_flag = false;
  bool held[2] = {false, false};
  bool fired[2] = {false, false};

  uint32_t gates[2] = {0, 0};
  uint32_t slides[2] = {0, 0};

  int LongVoice() const { return num_steps[1] > num_steps[0] ? 1 : 0; }

  static bool td_bit(uint32_t field, int n) { return (field >> n) & 1; }

  bool rand_bit(int prob) { return (int)random(100) < prob; }

  void reseed() {
    randomSeed(micros());
    seed = random(0, 65535);
    dirty = true;
  }

  void reseed_b() {
    randomSeed(micros() ^ 0x5bd1e995u); // a different stream from A's reseed, even in the same microsecond
    seed_b = random(0, 65535);
    dirty = true;
  }

  // Roll on demand (Digital 2): ignores locks, never moves the playhead
  void RollAB() {
    reseed();
    if (b_mode != B_AS_A) reseed_b();
  }
  void RollB() {
    if (b_mode == B_AS_A) b_mode = B_LOCK; // B needs its own seed to roll alone
    reseed_b();
  }
  void SetBMode(int m) {
    m = constrain(m, 0, (int)B_LAST);
    if (b_mode == B_AS_A && m != B_AS_A) seed_b = seed; // keep the pattern B has now
    b_mode = m;
    loops_b = 0;
    dirty = true;
  }
  void SetRollA(int m) { // 0 = locked, 1..4 = new seed every 1, 2, 4, 8 loops
    m = constrain(m, 0, 4);
    lock_seed = (m == 0);
    if (m > 0) roll_idx = m;
    loops = 0;
  }
  int RollA() const { return lock_seed ? 0 : roll_idx; }

  // Same generator as TB-3PO's apply_density(): the random stream does not depend on density,
  // only the gate threshold does. So with a locked seed, raising density only ADDS hits.
  void regenerate() {
    for (int v = 0; v < 2; v++) {
      const uint16_t sd = (v == 1 && b_mode != B_AS_A) ? seed_b : seed; // B follows A's seed unless it has its own
      randomSeed(((uint32_t)sd << 1) + v * 0x9E37 + 1); // each voice gets its own stream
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
  void DrawOptions();
};

// Rarely-run code lives in flash to conserve RAM1 (see Boilerplate.h)
FLASHMEM void TB3PODrums::Start() {
  lock_seed = 0;
  ties = true;
  num_steps[0] = num_steps[1] = 16;
  roll_idx = 1;
  loops = loops_b = 0;
  b_mode = B_AS_A;
  d2_mode = D2_RESET;
  fill_idx = 2;
  seed_b = 0;
  dens_enc[0] = 10; // 0..14, treated as -7..+7
  dens_enc[1] = 9;
  held[0] = held[1] = false;
  Reset();
  regenerate();
}

FLASHMEM void TB3PODrums::View() {
  if (cursor >= OPT_ROLL_A) DrawOptions();
  else DrawGraphics();
}

FLASHMEM void TB3PODrums::OnButtonPress() {
  if (cursor == TIES) ties = !ties;
  else CursorToggle();
}

FLASHMEM void TB3PODrums::AuxButton() {
  if (cursor == LOCK_SEED || cursor == OPT_ROLL_A) { // new seed on demand, even when locked
    reseed();
    regenerate();
    Reset();
  } else if (cursor == OPT_ROLL_B) { // new seed for B only
    RollB();
    regenerate();
  }
  CancelEdit();
}

FLASHMEM void TB3PODrums::OnEncoderMove(int direction) {
  if (!EditMode()) {
    MoveCursor(cursor, direction, MAX_CURSOR);
    // seed digits are only editable when locked
    if (!lock_seed && cursor >= DIGIT1 && cursor <= DIGIT4) cursor = (direction > 0) ? DENS_A : LOCK_SEED;
    return;
  }

  switch (cursor) {
  case LOCK_SEED: case OPT_ROLL_A:
    // One setting: 0 = locked, 1..4 = new seed every 1, 2, 4, 8 loops
    SetRollA(RollA() + direction);
    break;
  case OPT_ROLL_B: SetBMode(b_mode + direction); break;
  case OPT_D2: d2_mode = constrain(d2_mode + direction, 0, (int)D2_LAST); break;
  case OPT_FILL: fill_idx = constrain(fill_idx + direction, 0, 3); break;
  case DIGIT1: case DIGIT2: case DIGIT3: case DIGIT4: {
    const int shift_amt = (DIGIT4 - cursor) * 4;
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
  case LEN_A:
    num_steps[0] = constrain(num_steps[0] + direction, 1, TD_MAX_STEPS);
    break;
  case LEN_B:
    num_steps[1] = constrain(num_steps[1] + direction, 1, TD_MAX_STEPS);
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
  Pack(data, PackLocation { 32, 6 }, num_steps[1]);   // 0 (old presets) = same as A
  Pack(data, PackLocation { 40, 5 }, num_steps[0] - 1);
  Pack(data, PackLocation { 45, 3 }, roll_idx);
  Pack(data, PackLocation { 48, 4 }, dens_enc[1]);
  // new in this version, all in bits that older presets left at 0
  Pack(data, PackLocation { 52, 12 }, seed_b & 0xFFF);     // B's own seed, split over three fields
  Pack(data, PackLocation { 38, 2 }, (seed_b >> 12) & 3);
  Pack(data, PackLocation { 2, 2 }, (seed_b >> 14) & 3);
  Pack(data, PackLocation { 4, 3 }, b_mode);
  Pack(data, PackLocation { 7, 2 }, d2_mode);
  Pack(data, PackLocation { 9, 2 }, (fill_idx + 2) & 3);   // stored offset so old presets (0) read as +4
  return data;
}

FLASHMEM void TB3PODrums::OnDataReceive(uint64_t data) {
  lock_seed = Unpack(data, PackLocation { 0, 1 });
  ties = Unpack(data, PackLocation { 1, 1 });
  dens_enc[0] = constrain((int)Unpack(data, PackLocation { 12, 4 }), 0, 14);
  seed = Unpack(data, PackLocation { 16, 16 });
  num_steps[0] = Unpack(data, PackLocation { 40, 5 }) + 1;
  const int lb = Unpack(data, PackLocation { 32, 6 });
  num_steps[1] = lb ? constrain(lb, 1, TD_MAX_STEPS) : num_steps[0];
  roll_idx = constrain((int)Unpack(data, PackLocation { 45, 3 }), 1, 4); // old presets (0) -> every loop
  loops = loops_b = 0;
  seed_b = Unpack(data, PackLocation { 52, 12 }) | (Unpack(data, PackLocation { 38, 2 }) << 12) |
           (Unpack(data, PackLocation { 2, 2 }) << 14);
  b_mode = constrain((int)Unpack(data, PackLocation { 4, 3 }), 0, (int)B_LAST);
  d2_mode = Unpack(data, PackLocation { 7, 2 });
  fill_idx = (Unpack(data, PackLocation { 9, 2 }) + 2) & 3;
  dens_enc[1] = constrain((int)Unpack(data, PackLocation { 48, 4 }), 0, 14);
  density[0] = dens_enc[0];
  density[1] = dens_enc[1];
  regenerate();
  step[0] = step[1] = 0;
  reset_flag = true;
}

FLASHMEM void TB3PODrums::SetHelp() {
  //                    "-------" <-- Label size guide
  help[HELP_DIGITAL1] = "Clock";
  help[HELP_DIGITAL2] = d2_mode == D2_RESET ? "Reset" : d2_mode == D2_FILL ? "Fill" : d2_mode == D2_ROLL_AB ? "Roll AB" : "Roll B";
  help[HELP_CV1]      = "Dens A";
  help[HELP_CV2]      = "Dens B";
  help[HELP_OUT1]     = "Trig A";
  help[HELP_OUT2]     = "Trig B";
  help[HELP_EXTRA1]   = "";
  help[HELP_EXTRA2]   = "Ties: 303 slide gaps";
}

FLASHMEM __attribute__((noinline)) void TB3PODrums::DrawRow(int v, int y0) {
  for (int i = 0; i < num_steps[v]; i++) {
    const int x = 1 + (i % 16) * 4;
    const int y = y0 + (i / 16) * 4;
    if (td_bit(gates[v], i)) gfxRect(x, y, 3, 3);
    else gfxPixel(x + 1, y + 1);
    if (i == step[v]) gfxFrame(x - 1, y - 1, (x + 4 > 63) ? 4 : 5, 5); // last column: keep the frame on screen
  }
}

FLASHMEM __attribute__((noinline)) void TB3PODrums::DrawGraphics() {
  // Every row is drawn with its cursor underline 8 px below the text. The last underline must stay
  // inside the 64 px screen: a line at y = 64 wraps round to the top row.
  // The title and its underline (drawn by BaseView) take rows 0..10 and the edit-mode arrows reach row 12, so everything starts at row 14.
  // The last cursor underline is at kLenY + 8 = 62: it must stay on screen (64 wraps to the top row).
  static const int kSeedY = 14, kDensY = 24, kRowAY = 34, kRowBY = 44, kLenY = 54;

  gfxIcon(2, kSeedY, FAVORITE_ICON);
  gfxIcon(13, kSeedY, lock_seed ? LOCK_ICON : RANDOM_ICON);

  gfxPos(23, kSeedY);
  for (int i = 3; i >= 0; --i) {
    const int nib = (seed >> (i * 4)) & 0xF;
    if (nib <= 9) gfxPrint(nib);
    else {
      char sz[2] = { char('a' + nib - 10), 0 };
      gfxPrint(static_cast<const char*>(sz));
    }
  }
  if (!lock_seed) {
    gfxPrint(50, kSeedY, "R");
    gfxPrint((int)ROLL_VALS[roll_idx]);
  }

  // Densities, shown as -7..+7 magnitude like TB-3PO
  gfxPrint(1, kDensY, "A");
  if (density[0] < 7) gfxPrint(9, kDensY, "-");
  gfxPrint(15, kDensY, abs((int)density[0] - 7));
  gfxPrint(33, kDensY, "B");
  if (density[1] < 7) gfxPrint(41, kDensY, "-");
  gfxPrint(47, kDensY, abs((int)density[1] - 7));

  DrawRow(0, kRowAY);
  DrawRow(1, kRowBY);

  gfxPrint(1, kLenY, "A");
  gfxPrint(num_steps[0]);
  gfxPrint(24, kLenY, "B");
  gfxPrint(num_steps[1]);
  if (ties) gfxPrint(48, kLenY, "T");

  switch (cursor) {
  case LOCK_SEED: gfxSpicyCursor(12, kSeedY + 8, lock_seed ? 11 : 50, "Seed"); break;
  case DIGIT1: case DIGIT2: case DIGIT3: case DIGIT4:
    gfxCursor(23 + 6 * (cursor - DIGIT1), kSeedY + 8, 7); break;
  case DENS_A:
  case DENS_B: gfxCursor(1 + (cursor-DENS_A)*32, kDensY + 8, 26, "Density"); break;
  case LEN_A: gfxCursor(1, kLenY + 8, 18, "Len A"); break;
  case LEN_B: gfxCursor(24, kLenY + 8, 18, "Len B"); break;
  case TIES:  gfxCursor(48, kLenY + 8, 7); break;
  }
}

// Page 2: how each line rolls its seed, what Digital 2 does, and the Fill amount
FLASHMEM __attribute__((noinline)) void TB3PODrums::DrawOptions() {
  static const char *const kRollA[5] = {"Lock", "1 loop", "2 loops", "4 loops", "8 loops"};
  static const char *const kRollB[6] = {"As A", "Lock", "1 loop", "2 loops", "4 loops", "8 loops"};
  static const char *const kD2[4] = {"Reset", "Fill", "Roll AB", "Roll B"};
  static const int kY[4] = {15, 27, 39, 51};

  gfxPrint(1, kY[0], "A: ");
  gfxPrint(kRollA[RollA()]);
  gfxPrint(1, kY[1], "B: ");
  gfxPrint(kRollB[b_mode]);
  gfxPrint(1, kY[2], "D2 ");
  gfxPrint(kD2[d2_mode]);
  gfxPrint(1, kY[3], "Fill +");
  gfxPrint((int)kFill[fill_idx]);

  switch (cursor) {
  case OPT_ROLL_A: gfxSpicyCursor(19, kY[0] + 8, 6 * strlen(kRollA[RollA()]) + 1, "Roll A"); break;
  case OPT_ROLL_B: gfxSpicyCursor(19, kY[1] + 8, 6 * strlen(kRollB[b_mode]) + 1, "Roll B"); break;
  case OPT_D2:     gfxCursor(19, kY[2] + 8, 6 * strlen(kD2[d2_mode]) + 1, "Digital 2"); break;
  case OPT_FILL:   gfxCursor(37, kY[3] + 8, 7, "Fill amt"); break;
  }
}
