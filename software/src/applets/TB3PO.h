// Copyright (c) 2020, Logarhythm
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

// TB-3PO Hemisphere Applet
// A random generator of TB-303 style acid patterns, closely following 303 gate timings
// CV output 1 is pitch, CV output 2 is gates
// CV pitch out includes fixed-time exponential pitch slides timed as on 303s
// CV gates are output at 3v for normal notes and 5v for accented notes

// Contributions:
// Thanks to Github/Muffwiggler user Qiemem for adding reseed(), to break the small cycle of available seed values that was occurring in practice

// This copy has been extensively modified by djphazer

#ifdef __IMXRT1062__
#define ACID_HALF_STEPS 32
#else
#define ACID_HALF_STEPS 16
#endif
#define ACID_MAX_STEPS 32

class TB_3PO: public HemisphereApplet {
  public:

    enum TB3POCursor {
      LOCK_SEED, DIGIT1, DIGIT2, DIGIT3, DIGIT4,
      DENSITY, QSELECT, TRANS_MODE, LENGTH, HOLD_PITCH,

      MAX_CURSOR = HOLD_PITCH
    };

    const char * applet_name() { // Maximum 10 characters
      return "TB-3PO";
    }
    const uint8_t* applet_icon() { return PhzIcons::tb3P0; }

  void Start() {
    rand_apply_anim = 0;
    curr_step_semitone = 0;

    qselect = io_offset;
    set_quantizer_scale();

    density = 12;
    density_encoder_display = 0;

    num_steps = 16;

    gate_off_tick = 0;
    slide_timeout_tick = 0;
    cycle_time = 0;

    curr_gate_cv = 0;
    curr_pitch_cv = 0;

    slide_start_cv = 0;
    slide_end_cv = 0;

    lock_seed = 0;
    Reset();
  }

  void Reset() {
    if (lock_seed < 1) reseed();
    step = 0;
    reset_flag = 1;
    curr_gate_cv = 0;
    gate_off_tick = 0;
    slide_timeout_tick = 0;
  }

  void Controller() {
    const uint32_t this_tick = HS::get_tick();

    // Transport Stop Detection: drop gate immediately when clock stops
    bool is_clock_running = HS::clock_m.IsRunning();
    if (was_clock_running && !is_clock_running) {
      curr_gate_cv = 0;
      gate_off_tick = 0;
      slide_timeout_tick = 0;
      Out(1, 0);
    }
    was_clock_running = is_clock_running;

    if (Clock(1)) {
      Reset();
    }

    transpose_amt = SemitoneIn(0);

    if (EditMode() && cursor == 5) density_auto[step] = density_encoder;
    const int den_ = (density_auto_enabled ? density_auto[step] : density_encoder);
    density_cv = Proportion(DetentedIn(1), HEMISPHERE_MAX_INPUT_CV, 15);
    density = static_cast<uint8_t>(constrain(den_ + density_cv, 0, 14));

    bool clocked = Clock(0);
    if (clocked) {
      cycle_time = ClockCycleTicks(0); // Track latest interval of clock 0 for gate timings

      regenerate_if_density_or_scale_changed(); // Flag to do the actual update at end of Controller()

      //StartADCLag();

      int step_pv = step;

      // step advance if reset not held
      if (!reset_flag && !Gate(1)) {
        step = get_next_step(step);
      }

      if (step_is_slid(step_pv)) {
        // Glide from previous step pitch
        //slide_start_cv = get_pitch_for_step(step_pv);
        //curr_pitch_cv = slide_start_cv;

        // Start glide from whereever we are
        slide_start_cv = curr_pitch_cv;
        slide_resid = 0;
        slide_end_cv = get_pitch_for_step(step);
      } else if (!hold_pitch || step_is_gated(step)) {
        // No glide but new pitch
        curr_pitch_cv = get_pitch_for_step(step);
        slide_start_cv = curr_pitch_cv;
        slide_end_cv = curr_pitch_cv;
        slide_resid = 0;
      }

      if (step_is_gated(step) || step_is_slid(step_pv)) {
        // 3V or 6V for accent
        curr_gate_cv = (1 + step_is_accent(step)) * HEMISPHERE_3V_CV;

        uint32_t gate_time = (cycle_time / 2); // multiplier of 2
        gate_off_tick = this_tick + gate_time;
        slide_timeout_tick = this_tick + cycle_time + (cycle_time / 2);
      }

      curr_step_semitone = get_semitone_for_step(step);
      reset_flag = 0;
    }

    if (curr_gate_cv > 0) {
      if (gate_off_tick > 0 && this_tick >= gate_off_tick) {
        gate_off_tick = 0;

        if (!step_is_slid(step)) {
          curr_gate_cv = 0;
        }
      }

      // If a slide step held gate high, but clock stopped (no clock for > 1.5 cycles),
      // kill gate so it never hangs indefinitely
      if (step_is_slid(step) && slide_timeout_tick > 0 && this_tick >= slide_timeout_tick) {
        curr_gate_cv = 0;
        slide_timeout_tick = 0;
      }
    }

    if (curr_pitch_cv != slide_end_cv) {
      // Exponential, fixed-time glide in both directions (303-style: ~60ms to settle).
      // Each core tick closes SLIDE_K/65536 of the remaining distance. Position is kept
      // with 8 fractional bits so small steps (and upward slides) are not truncated away.
      // SLIDE_K = 65536 * (1 - exp(-1 / (15ms * 16666Hz))) ~= 262
      static constexpr int64_t SLIDE_K = 262;
      static constexpr int32_t SLIDE_SNAP = 8; // snap when within ~1/16 semitone (128 units/semitone)

      const int64_t pos_fp = ((int64_t(curr_pitch_cv) << 8) + slide_resid);
      const int64_t err_fp = (int64_t(slide_end_cv) << 8) - pos_fp;

      if (err_fp > -(SLIDE_SNAP << 8) && err_fp < (SLIDE_SNAP << 8)) {
        curr_pitch_cv = slide_end_cv;
        slide_resid = 0;
      } else {
        const int64_t new_fp = pos_fp + ((err_fp * SLIDE_K) >> 16);
        curr_pitch_cv = int32_t(new_fp >> 8);
        slide_resid = int32_t(new_fp & 0xFF);

        // Never overshoot the slide's span
        if (slide_start_cv < slide_end_cv) {
          CONSTRAIN(curr_pitch_cv, slide_start_cv, slide_end_cv);
        } else {
          CONSTRAIN(curr_pitch_cv, slide_end_cv, slide_start_cv);
        }
      }
    }

    Out(0, curr_pitch_cv);
    Out(1, curr_gate_cv);

    // Timesliced generation of new patterns, if triggered
    // Do this last to not interfere with the body of the time for this hemisphere's update
    // (This is speculation without knowing how to best profile performance on this system)
    update_regeneration();
  }

  void View() final;

  void OnButtonPress() override {
    if (cursor == TRANS_MODE) {
      transpose_in_semitones ^= 1;
    } else if (cursor == HOLD_PITCH) {
      hold_pitch ^= 1;
    } else
      CursorToggle();
  }

  void AuxButton() {
    if (cursor == DENSITY) {
      density_auto_enabled = !density_auto_enabled;
    }
    if (cursor == QSELECT) {
      HS::QuantizerEdit(qselect);
    }
    if (cursor == LENGTH) {
      no_slides ^= 1;
    }
    CancelEdit();
  }

  void OnEncoderMove(int direction) {
    if (!EditMode()) { // move cursor
      MoveCursor(cursor, direction, MAX_CURSOR);

      if (!lock_seed && cursor == 1) cursor = 5; // skip from 1 to 5 if not locked
      if (!lock_seed && cursor == 4) cursor = 0; // skip from 4 to 0 if not locked

      return;
    }

    // edit param
    switch (cursor) {
    case LOCK_SEED:
      lock_seed += direction;
      if (lock_seed > 1 || lock_seed < 0) {
        Reset();
      }
      CONSTRAIN(lock_seed, 0, 1);
      break;
    case DIGIT1:
    case DIGIT2:
    case DIGIT3:
    case DIGIT4: { // Editing one of the 4 hex digits of the seed
      int byte_offs = 4 - cursor;
      int shift_amt = byte_offs * 4;

      uint32_t nib = (seed >> shift_amt) & 0xf; // Abduct the nibble
      uint8_t c = nib;
      c = constrain(c + direction, 0, 0xF); // Edit the nibble
      nib = c;
      uint32_t mask = 0xf;
      seed &= ~(mask << shift_amt); // Clear bits where this nibble lives
      seed |= (nib << shift_amt); // Move the nibble to its home

      regenerate_all();
      break;
    }
    case DENSITY: // density
      density_encoder = constrain(density_encoder + direction, 0, 14); // Treated as a bipolar -7 to 7 in practice
      density_auto[step] = density_encoder;
      density_encoder_display = 400; // How long to show the encoder version of density in the number display for

      break;
    case QSELECT:
      qselect = constrain(qselect + direction, 0, QUANT_CHANNEL_COUNT - 1);
      set_quantizer_scale();
      break;
    case LENGTH: // pattern length
      num_steps = constrain(num_steps + direction, 1, 32);
      break;
    } //switch
  } //OnEncoderMove

  uint64_t OnDataRequest() {
    uint64_t data = 0;

    // old scale and root settings were here:
    //Pack(data, PackLocation { 0, 8 }, GetScale(0));
    //Pack(data, PackLocation { 8, 4 }, GetRootNote(0));

    Pack(data, PackLocation { 0, 1 }, lock_seed);
    Pack(data, PackLocation { 1, 1 }, transpose_in_semitones);

    Pack(data, PackLocation { 12, 4 }, density_encoder);
    Pack(data, PackLocation { 16, 16 }, seed);
    // old octave setting was here:
    //Pack(data, PackLocation { 32, 8 }, q.octave);
    Pack(data, PackLocation { 40, 5 }, num_steps - 1);

    Pack(data, PackLocation { 48, 4 }, qselect);

    Pack(data, PackLocation { 52, 1 }, hold_pitch);

    return data;
  }

  void OnDataReceive(uint64_t data) {
    lock_seed = Unpack(data, PackLocation { 0, 1 });
    transpose_in_semitones = Unpack(data, PackLocation { 1, 1 });

    density_encoder = Unpack(data, PackLocation { 12, 4 });
    seed = Unpack(data, PackLocation { 16, 16 });

    num_steps = Unpack(data, PackLocation { 40, 5 }) + 1;
    qselect = Unpack(data, PackLocation { 48, 4 });
    CONSTRAIN(qselect, 0, QUANT_CHANNEL_COUNT - 1);

    set_quantizer_scale();

    hold_pitch = Unpack(data, PackLocation { 52, 1 });

    CONSTRAIN(density_encoder, 0, 14); // Internally just positive
    density = density_encoder;

    // Restore all seed-derived settings!
    regenerate_all();

    // Reset step position
    step = 0;
    reset_flag = 1;
  }

protected:
  void SetHelp() {
        //                    "-------" <-- Label size guide
        help[HELP_DIGITAL1] = "Clock";
        help[HELP_DIGITAL2] = "Regen";
        help[HELP_CV1]      = transpose_in_semitones? "Root":"Transp";
        help[HELP_CV2]      = "Density";
        help[HELP_OUT1]     = "Pitch";
        help[HELP_OUT2]     = "Gate";
        help[HELP_EXTRA1] = "";
        help[HELP_EXTRA2] = "Glide on the side!";
       //                   "---------------------" <-- Extra text size guide
    }

private:
  int cursor = 0;

  // User settings

  int lock_seed; // If 1, the seed won't randomize (and manual editing is enabled)
  bool no_slides = false;
  bool hold_pitch = true;
  bool transpose_in_semitones = false;

  uint16_t seed; // The random seed that deterministically builds the sequence

  uint8_t density; // The density parameter controls a couple of things at once. Its 0-14 value is mapped to -7..+7 range
  // The larger the magnitude from zero in either direction, the more dense the note patterns are (fewer rests)
  // For values mapped < 0 (e.g. left range,) the more negative the value is, the less chance consecutive pitches will
  // change from the prior pitch, giving repeating lines (note: octave jumps still apply)

  uint8_t current_pattern_density; // Track what density value was used to generate the current pattern (to detect if regeneration is required)

  // Density controls (Encoder sets center point, CV can apply +-)
  int density_encoder; // density value contributed by the encoder (center point)
  int density_auto[ACID_MAX_STEPS]; // motion recording
  bool density_auto_enabled = 0;
  int density_cv; // density value (+-) contributed by CV
  int density_encoder_display; // Countdown of frames to show the encoder's density value (centerpoint)
  uint8_t num_steps; // How many steps of the generated pattern to play before looping

  // Playback
  uint8_t step = 0; // Current sequencer step
  bool reset_flag = 0; // prevent stepping forward after a reset

  int32_t transpose_amt; // in semitones or scale degrees
  bool was_clock_running = false;

  // Generated sequence data
  uint32_t gates = 0; // Bitfield of gates;  ((gates >> step) & 1) means gate
  uint32_t slides = 0; // Bitfield of slide steps; ((slides >> step) & 1) means slide
  uint32_t accents = 0; // Bitfield of accent steps; ((accents >> step) & 1) means accent
  uint32_t oct_ups = 0; // Bitfield of octave ups
  uint32_t oct_downs = 0; // Bitfield of octave downs
  uint8_t notes[ACID_MAX_STEPS]; // Note values

  int qselect = io_offset;
  uint8_t scale_size; // The size of the currently set quantizer scale (for octave detection, etc)
  uint8_t current_pattern_scale_size; // Track what size scale was used to render the current pattern (for change detection)

  // For gate timing as ~32nd notes at tempo, detect clock rate like a clock multiplier
  uint32_t gate_off_tick; // Scheduled cycle at which the gate should be turned off (when applicable)
  uint32_t slide_timeout_tick = 0;
  uint32_t cycle_time; // Cycle time between the last two clock inputs

  // CV output values
  int32_t curr_gate_cv = 0;
  int32_t curr_pitch_cv = 0;

  // Pitch slide cv tracking
  int32_t slide_start_cv = 0;
  int32_t slide_end_cv = 0;
  int32_t slide_resid = 0; // fractional bits (1/256 units) of the sliding pitch

  // Display
  int curr_step_semitone = 0; // The pitch converted to nearest semitone, for showing as an index onto the keyboard
  uint8_t rand_apply_anim = 0; // Countdown to animate icons for when regenerate occurs

  uint8_t regenerate_phase = 0; // Split up random generation over multiple frames

  // Get the cv value to use for a given step including root + transpose values
  int get_pitch_for_step(int step_num) {
    int quant_note = 64 + int(notes[step_num]);

    if (!transpose_in_semitones) {
      // transpose in scale degrees, proportioned from semitones
      quant_note += transpose_amt * scale_size / 12;
    }

    // Transpose by one octave up or down if flagged to (note this is one full span of whatever scale is active to give doubling octave behavior)
    if (step_is_oct_up(step_num)) {
      quant_note += scale_size;
    } else if (step_is_oct_down(step_num)) {
      quant_note -= scale_size;
    }

    CONSTRAIN(quant_note, 0, 127);

    //return QuantizerLookup(0, 64);  // Test: note 64 is definitely 0v=c4 if output directly, on ALL scales

    return HS::QuantizerLookup(qselect, quant_note) + (transpose_in_semitones * transpose_amt << 7);
  }

  int get_semitone_for_step(int step_num) {
    // Don't add in octaves-- use the current quantizer limited to the base octave
    int quant_note = 64 + notes[step_num]; // + transpose_note_in;
    int32_t cv_note = HS::QuantizerLookup(qselect, constrain(quant_note, 0, 127));
    return (MIDIQuantizer::NoteNumber(cv_note)) % 12;
  }

  void reseed() {
    randomSeed(micros());
    seed = random(0, 65535); // 16 bits
    regenerate_all();
  }

  void regenerate_all() {
    regenerate_phase = 1; // Set to regenerate on loop
    rand_apply_anim = 40; // Show that regenerate started (anim for this many display updates)
  }

  void regenerate_if_density_or_scale_changed() {
    // Skip if density has not changed, or if currently regenerating
    if (regenerate_phase == 0) {
      if (density != current_pattern_density || scale_size != current_pattern_scale_size) {
        regenerate_phase = 1; // regenerate all since pitches take density into account
      }
    }
  }

  // Amortize random generation over multiple frames
  void update_regeneration() {
    if (regenerate_phase == 0) {
      return;
    }

    randomSeed(seed + regenerate_phase); // Ensure random()'s seed at each phase for determinism (note: offset to decouple phase behavior correllations that would result)

#ifdef __IMXRT1062__
    // Teensy 4.x has enough power to regen all at once, yeah?
    regenerate_pitches();
    apply_density();

    regenerate_phase = 0;
    randomSeed(micros()); // restore true random
#else
    switch (regenerate_phase) {
      // 1st set of 16 steps
    case 1:
      regenerate_pitches();
      ++regenerate_phase;
      break;
    case 2:
      apply_density();
      ++regenerate_phase;
      break;
      // 2nd set of 16 steps
    case 3:
      regenerate_pitches();
      ++regenerate_phase;
      break;
    case 4:
      apply_density();
      regenerate_phase = 0;
      randomSeed(micros()); // restore true random
      break;
    default:
      break;
    }
#endif
  }

  // Generate the notes sequence based on the seed and modified by density
  void regenerate_pitches() {
    bool bFirstHalf = regenerate_phase < 3;

    // How much pitch variety to use from the available pitches (one of the factors of the 'density' control when < centerpoint)
    uint8_t pitch_change_dens = get_pitch_change_density();
    int available_pitches = 0;
    if (scale_size > 0) {
      if (pitch_change_dens > 7) {
        available_pitches = scale_size - 1;
      } else if (pitch_change_dens < 2) {
        // Give the behavior of just the root note (0) at lowest density, and 0&1 at 2nd lowest (for 303 half-step style)
        available_pitches = pitch_change_dens;
      } else // Range 3-7
      {
        int range_from_scale = scale_size - 3;
        if (range_from_scale < 4) // Ok to saturate at full note count
        {
          range_from_scale = 4;
        }
        // Range from 2 pitches to just <= full scale available
        available_pitches = 3 + Proportion(pitch_change_dens - 3, 4, range_from_scale);
        CONSTRAIN(available_pitches, 1, scale_size - 1);
      }
    }

    if (bFirstHalf) {
      oct_ups = 0;
      oct_downs = 0;
    }

    int max_step = (bFirstHalf ? ACID_HALF_STEPS : ACID_MAX_STEPS);
    for (int s = (bFirstHalf ? 0 : ACID_HALF_STEPS); s < max_step; s++) {
      int force_repeat_note_prob = 50 - (pitch_change_dens * 6);
      if (s > 0 && rand_bit(force_repeat_note_prob)) {
        notes[s] = notes[s - 1];
      } else {
        notes[s] = random(available_pitches + 1); // random(max) returns 0 to max-1

        oct_ups <<= 1;
        oct_downs <<= 1;

        uint8_t coinflip = random(200);
        if (coinflip < 80) { // 40% chance of up or down
          if (coinflip & 1) { // odd
            oct_ups |= 0x1;
          } else { // even
            oct_downs |= 0x1;
          }
        }
      }
    }

    if (scale_size == 0) {
      scale_size = 12;
    }

    current_pattern_scale_size = scale_size;
  }

  // Change pattern density without affecting pitches
  void apply_density() {
    uint8_t latest_slide = 0; // Track previous bit for some algos
    uint8_t latest_accent = 0; // Track previous bit for some algos

    // Get gate probability from the 'density' value
    int on_off_dens = get_on_off_density();
    int densProb = 10 + on_off_dens * 14; // Should start >0 and reach 100+

    bool bFirstHalf = regenerate_phase < 3;
    if (bFirstHalf) {
      gates = 0;
      slides = 0;
      accents = 0;
    }

    for (int i = 0; i < ACID_HALF_STEPS; ++i) {
      gates <<= 1;
      gates |= rand_bit(densProb);

      // Less probability of consecutive slides
      slides <<= 1;
      latest_slide = rand_bit((latest_slide ? 10 : 18));
      slides |= latest_slide;

      // Less probability of consecutive accents
      accents <<= 1;
      latest_accent = rand_bit((latest_accent ? 7 : 16));
      accents |= latest_accent;
    }

    current_pattern_density = density;
  }

  int get_on_off_density() {
    int note_dens = int(density) - 7;
    return abs(note_dens);
  }

  uint8_t get_pitch_change_density() {
    return constrain(density, 0, 8); // Note that the right half of the slider is clamped to full range
  }

  bool step_is_gated(int step_num) {
    return (gates & (0x01 << step_num));
  }

  bool step_is_slid(int step_num) {
    if (no_slides) return false;
    return (slides & (0x01 << step_num));
  }

  bool step_is_accent(int step_num) {
    return (accents & (0x01 << step_num));
  }

  bool step_is_oct_up(int step_num) {
    return (oct_ups & (0x01 << step_num));
  }

  bool step_is_oct_down(int step_num) {
    return (oct_downs & (0x01 << step_num));
  }

  int get_next_step(int step_num) {
    if (++step_num >= num_steps) {
      return 0;
    }
    return step_num; // Advanced by one
  }

  bool rand_bit(int prob) {
    return (int)random(100) < prob;
  }

  // deprecated - only used to cache num_notes
  void set_quantizer_scale() {
    const int new_scale = HS::GetScale(qselect);
    const braids::Scale &quant_scale = OC::Scales::GetScale(new_scale);
    scale_size = quant_scale.num_notes; // Track this scale size for octaves and display
  }

  void DrawGraphics() {
    int heart_y = 15;
    int die_y = 15;
    if (rand_apply_anim > 0) {
      --rand_apply_anim;

      if (rand_apply_anim > 20) {
        heart_y = 13;
      } else {
        die_y = 13;
      }
    }

    // Heart represents the seed/favorite
    gfxIcon(4, heart_y, FAVORITE_ICON);
    gfxIcon(15, (lock_seed ? 15 : die_y), (lock_seed ? LOCK_ICON : RANDOM_ICON));

    // Show the 16-bit seed as 4 hex digits
    int disp_seed = seed; //0xABCD // test display accuracy
    char sz[2];
    sz[1] = 0; // Null terminated string for easy print
    gfxPos(25, 15);
    for (int i = 3; i >= 0; --i) {
      // Grab each nibble in turn, starting with most significant
      int nib = (disp_seed >> (i * 4)) & 0xF;
      if (nib <= 9) {
        gfxPrint(nib);
      } else {
        sz[0] = 'a' + nib - 10;
        gfxPrint(static_cast<const char *>(sz));
      }
    }

    // Display density 

    int gate_dens = get_on_off_density();
    uint8_t pitch_dens = get_pitch_change_density();

    int xd = 5 + 7 - gate_dens;
    int yd = (64 * pitch_dens) / 256; // Multiply for better fidelity
    gfxBitmap(12 - xd, 27 + yd, 8, NOTE4_ICON);
    gfxBitmap(12, 27 - yd, 8, NOTE4_ICON);
    gfxBitmap(12 + xd, 27, 8, NOTE4_ICON);

    // Display a number value for density
    int dens_display = gate_dens;
    bool dens_neg = false;
    if (density_encoder_display > 0) {
      // The density encoder value was recently changed, so show it momentarily instead of the cv+encoder value normally shown
      --density_encoder_display;
      dens_display = abs(density_encoder - 7); //Map from 0 to 14 --> -7 to 7
      dens_neg = density_encoder < 7;

      if (density_cv != 0) // When cv is applied, show that this is the centered value being displayed
      {
        // Draw a knob to the left to represent the centerpoint being set
        gfxCircle(3, 40, 3);
        gfxLine(3, 38, 3, 40);
      }

    } else {
      dens_display = gate_dens;
      dens_neg = density < 7;
      // Indicate if cv is affecting the density
      if (density_cv != 0) // Density integer contribution from CV (not raw cv)
      {
        gfxBitmap(22, 37, 8, CV_ICON);
      }
    }

    if (dens_neg) {
      gfxPrint(8, 37, "-"); // Print minus sign this way to right-align the number
    }
    gfxPrint(14, 37, dens_display);
    if (density_auto_enabled) gfxFrame(8, 35, 16, 11, true);

    if (cursor == QSELECT || cursor == TRANS_MODE) {
      const char txt[] = { 'Q', char('1' + qselect), '\0' };
      gfxPrint(44, 26, txt);
      gfxPrint(38, 36, transpose_in_semitones? "Root":"Deg");
    } else {
      // Show scale and root note like old times
      gfxPrint(36, 26, HS::GetQuantEngine(qselect), false);
    }

    // Current / total steps
    int display_step = step + 1; // Protocol droids know that humans count from 1
    gfxPrint(1 + pad(10, display_step), 47, display_step); // Pad x enough to hold width steady
    gfxPrint("/");
    gfxPrint(num_steps);
    if (hold_pitch) {
      gfxPrint(32, 47, "H"); // Indicate hold pitch mode
    }

    // Show octave icons
    if (step_is_oct_down(step)) {
      gfxBitmap(41, 54, 8, DOWN_BTN_ICON);
    } else if (step_is_oct_up(step)) {
      gfxBitmap(41, 54, 8, UP_BTN_ICON);
    }

    gfxPrint(49, 55, OC::Strings::note_names_unpadded[curr_step_semitone]);
    //gfxPrint(49, 55, curr_step_semitone);

    // Draw a TB-303 style octave of a piano keyboard, indicating the playing pitch 
    int x = 1;
    const int keyPatt = 0x054A; // keys encoded as 0=white 1=black, starting at c, backwards:  b  0 0101 0100 1010
    for (int i = 0; i < 12; ++i) {
      // Black key?
      const int y = ((keyPatt >> i) & 0x1) ? 56 : 61;

      // Two white keys in a row E and F
      if (i == 5) x += 3;

      if (curr_step_semitone == i && step_is_gated(step)) // Only render a pitch if gated
      {
        gfxRect(x - 1, y - 1, 5, 4); // Larger box

      } else {
        gfxRect(x, y, 3, 2); // Small filled box
      }
      x += 3;
    }

    if (step_is_accent(step)) {
      gfxPrint(37, 46, "!");
    }

    if (step_is_slid(step) || no_slides) {
      gfxBitmap(42, 46, 8, BEND_ICON);
    }
    if (no_slides) {
      gfxPrint(42, 46, "X");
    }
    if (hold_pitch && !step_is_gated(step)) {
      gfxPrint(42, 46, "-");
    }

    // Show that the "slide circuit" is actively
    // sliding the pitch (one step after the slid step)
    if (curr_pitch_cv != slide_end_cv) {
      gfxBitmap(52, 46, 8, WAVEFORM_ICON);
    }

    // Draw edit cursor
    switch (cursor) {
    case LOCK_SEED:
      gfxCursor(14, 23, lock_seed ? 11 : 36, "Seed"); // Seed = auto-randomize / locked-manual
      break;
    case DIGIT1:
    case DIGIT2:
    case DIGIT3:
    case DIGIT4: // seed, 4 positions (1-4)
      gfxCursor(25 + 6 * (cursor - 1), 23, 7);
      break;
    case DENSITY:
      gfxSpicyCursor(9, 45, 14, "Density");
      gfxIcon(26, 37, LEFT_ICON);
      break;
    case QSELECT:
      gfxSpicyCursor(44, 34, 13, "Q-engine");
      gfxIcon(35, 26, RIGHT_ICON);
      if (EditMode()) {
        // overlay preview of scale + root
        gfxPrint(36, 36, HS::GetQuantEngine(qselect));
      }
      break;
    case TRANS_MODE:
      gfxIcon(31, 36, RIGHT_ICON);
      break;
    case LENGTH:
      gfxSpicyCursor(20, 54, 12, 8, "Length");
      gfxIcon(33, 47, LEFT_ICON, true);
      break;
    case HOLD_PITCH:
      gfxFrame(31, 45, 9, 11, true);
      gfxIcon(41, 47, LEFT_ICON, true);
      break;
    }
  }

};

FLASHMEM void TB_3PO::View() {
  DrawGraphics();
}
