/*
 * WAV file player applet
 *    by djphazer
 *    based on TeensyVariablePlayback library by Nic Newdigate
 *
 * It looks in the root directory of the SD card for the
 * selected file, by number, in the format:
 *   000.WAV
 *   001.WAV
 *   002.WAV
 *   ...
 *
 * All sampling rates should work, but they must be 16-bit.
 *
 * Sync mode will automatically lock tempo with the internal clock.
 *
 * Use AuxButton (X or Y) for Play/Stop.
 *
 */

#include <TeensyVariablePlayback.h>

class WavPlayerApplet : public HemisphereAudioAppletF32 {
public:
  const uint64_t applet_id() override {
    return strhash("WavPlay");
  }
  const char* applet_name() {
    return "WavPlay";
  }

  void Start() {
    for (int i = 0; i < Channels(); i++) {
      PatchCableF32(InputF32(), i, mixer[i], 3);
      mixer[i].gain(3, 1.0);
      PatchCableF32(mixer[i], 0, OutputF32(), i);
      PatchCable(wavplayer, i, converter, i);
      PatchCableF32(converter, i, hpfilter[i], 0);
      PatchCableF32(converter, i, mixer[i], 0);
      PatchCableF32(hpfilter[i], 2, mixer[i], 1);
      PatchCableF32(hpfilter[i], 0, mixer[i], 2);
    }

    hpfilter[0].resonance(1.0);
    hpfilter[1].resonance(1.0);
    SetFilter(0);

    // -- SD card WAV players
    if (!SDcard_Ready) {
      SERIAL_PRINTLN("Unable to access the SD card");
    }
    else {
      wavplayer.enableInterpolation(true);
      wavplayer.setBufferInPSRAM(false);
    }
  }
  void Unload() {
    wavplayer.close();
    ReportLoadError(newdigate::PlaybackLoadError::None);
    wavplayer_ready = false;
    wavplayer_reload = true;
    wavplayer_playtrig = false;
    stop_requested = false;
    retrig = false;
    syncloopstart = false;
    sync_trig = false;
    loop_on = false;
    loop_count = 0;
    AllowRestart();
  }

  void Reset() override {
    playstop_cv.Reset();
  }

  void Controller() {
    // CV control for sample select (relative offset, like START_BEAT_CV).
    // Live by default; with S&H on, CV is sampled on play trigger (CV or AuxButton).
    if (!file_select_sh) SampleFileSelect(true);

    djfilter_mod = constrain(djfilter + djfilter_cv.InRescaled(128), -64, 64);
    SetFilter(filter_on * djfilter_mod);

    float gain = dbToScalar(level) + level_cv.InF(0.0f);
    if (gain < 0.0f) gain = 0.0f;

    FileLevel(gain);
    const float rate = constrain(0.01f * playrate + playrate_cv.InF(0.0f), -2.0f, 2.0f);
    if (tempo_sync)
      FileMatchTempo(rate);
    else
      FileRate(rate);

    start_beat_mod = constrain(start_beat + start_beat_cv.SemitoneIn(), 0, 999);

    if (HS::clock_m.EndOfBeat()) {
      if (loop_length && loop_on) {
        if (++loop_count >= loop_length)
          retrig = true;
      }

      if (FileIsPlaying())
        sync_trig = true;
    }

    if (playstop_retrig && playstop_cv.Clock()) {
      if (file_select_sh) SampleFileSelect(false);
      if (FileIsPlaying())
        retrig = true;
      else
        StartPlaying();
    }
    if (!playstop_retrig && playstop_cv.Clock()) {
      ToggleFilePlayer();
    }

    titlestat[7] = FileIsPlaying() ? '*' : ' ';
    titlestat[8] = (filter_on) ? '/' : ' ';

    if (!HS::clock_m.IsRunning() || HS::clock_m.EndOfBeat())
      go_time = true;
  }

  void mainloop() {
    if (SDcard_Ready) {
        if (stop_requested) {
          stop_requested = false;
          wavplayer_playtrig = false;
          retrig = false;
          syncloopstart = false;
          sync_trig = false;
          loop_on = false;
          wavplayer.setBeatStart(start_beat_mod);
          wavplayer.stop();
        }

        if (wavplayer_reload) {
          wavplayer_reload = false;
          FileLoad();
        }

        if (wavplayer_ready && !loop_on)
          wavplayer.setBeatStart(start_beat_mod);

        if (wavplayer_playtrig && (go_time || !tempo_sync)) {
          wavplayer.play();
          loop_count = 0;
          wavplayer_playtrig = false;
        }

        if (syncloopstart && go_time) {
          ToggleLoop();
          if (cursor == LOOP_ENABLE)
            SetTimedLabel(loop_on ? "Loop On" : "Loop Off");
          syncloopstart = false;
          retrig = false;
        }
        if (retrig) {
          if (wavplayer.available()) {
            wavplayer.retrigger();
            loop_count = 0;
          }
          retrig = false;
        }


        if (tempo_sync && sync_trig) {
          wavplayer.syncTrig();
          sync_trig = false;
        }
    }
  }

  void View() {
    if (!SDcard_Ready) {
      gfxPrint(4, 25, "NO SD CARD!!");
      return;
    }
    int y = 13;

    gfxStartCursor(1, y);
    gfxPrintfn(1, y, 0, "%03u", file_select_mod);
    gfxEndCursor(cursor == FILE_NUM, "FileSel");

    if (wavplayer_ready && !wavplayer_reload)
      gfxFrame(20, y+5, 2, 2);

    gfxStartCursor(23, y-1);
    gfxPrint(file_select_cv);
    gfxEndCursor(cursor == FILE_NUM_CV, false, file_select_cv.InputName(), "FileCV");

    if (file_select_sh) gfxIcon(33, y-1, LINK_ICON);
    if (cursor == FILE_SH)
      gfxFrame(32, y-2, 10, 10, true);

    gfxStartCursor(43, y-1);
    gfxPrint(playstop_cv);
    if (!playstop_cv.enabled())
      gfxPixel(gfxGetPrintPosX() - 1, y + 3);
    gfxEndCursor(cursor == PLAYSTOP_GATE_CV, false, playstop_cv.InputName(), "PlayTrig");

    gfxIcon(53, y-1, playstop_retrig ? TR_ICON : OPEN_ICON);

    y += 10;

    gfxIcon(1, y, FileIsPlaying() ? PLAY_ICON : STOP_ICON);

    if (wavplayer_ready) {
      const float bpm = GetFileBPM();
      // Round for display only; the playback engine keeps the original tempo.
      if (!(bpm >= 0.0f)) gfxPrint(10, y, "0.0");
      else if (bpm >= 999.95f) gfxPrint(10, y, "1k+");
      else {
        const unsigned tenths = unsigned(double(bpm) * 10.0 + 0.5);
        gfxPrintfn(10, y, 0, "%u.%u", tenths / 10, tenths % 10);
      }
    } else
      gfxPrint(10, y, "(--)");

    if (cursor == FILTER_PARAM && EditMode()) {
      gfxClear(47, y, 17, 10);
      gfxStartCursor(47, y);
      if (djfilter)
        gfxPrint(djfilter > 0 ? "HP" : "LP");
      else {
        gfxPrint(50, y, "X");
        gfxPos(59, y); // retain the two-character cursor width
      }
      gfxEndCursor(true, true, nullptr, "Filter");
    } else {
      gfxStartCursor(47, y);
      gfxPrintIcon(filter_on ? SLEW_ICON : PhzIcons::tuner);
      gfxEndCursor(cursor == FILTER_PARAM, true, nullptr, "Filter");

      gfxStartCursor(56, y);
      gfxPrint(djfilter_cv);
      gfxEndCursor(cursor == FILTER_CV, false, djfilter_cv.InputName(), "FilterCV");
    }

    if (filter_on) {
      const int w = abs(djfilter_mod);
      const int x = (djfilter_mod < 0) ? (63 - w) : 0;
      gfxInvert(x, y-2, w, 2);
    }

    if (cursor == FILE_SH)
      gfxIcon(33, y-4, UP_BTN_ICON);
    if (cursor == PLAYSTOP_RETRIG)
      gfxIcon(53, y-4, UP_BTN_ICON);

    y += 10;
    if (FileIsPlaying()) {
      uint32_t tmilli = GetFileTime();
      uint32_t tsec = tmilli / 1000;
      uint32_t tmin = tsec / 60;
      tmilli %= 1000;
      tsec %= 60;

      gfxPos(1, y);
      graphics.printf("%02lu:%02lu.%03lu", tmin, tsec, tmilli);
    }

    y += 10;
    // param pages
    if (cursor < START_BEAT) {
      gfxPrint(1, y, "Amp:");
      gfxStartCursor();
      graphics.printf("%3ddB", level);
      gfxEndCursor(cursor == LEVEL, "Gain");
      gfxStartCursor(56, y);
      gfxPrint(level_cv);
      gfxEndCursor(cursor == LEVEL_CV, false, level_cv.InputName(), "Gain CV");

      y += 10;
      gfxPrint(1, y, tempo_sync ? "Sync:" : "Rate:");
      gfxStartCursor();
      graphics.printf("%4d", playrate);
      gfxEndCursor(cursor == PLAYRATE, true, nullptr, "PlayRate");
      gfxStartCursor(56, y);
      gfxPrint(playrate_cv);
      gfxEndCursor(cursor == PLAYRATE_CV, false, playrate_cv.InputName(), "Rate CV");
    } else { // if (cursor >= START_BEAT)
      gfxIcon(1, y, PULSES_ICON);
      gfxStartCursor(11, y);
      graphics.printf("%4u", ((cursor == START_BEAT && EditMode()) ? start_beat : start_beat_mod) + 1);
      gfxEndCursor(cursor == START_BEAT, "StartBeat");
      if (start_beat_cv.enabled() &&
          !(cursor == START_BEAT && EditMode()) &&
          start_beat_mod != start_beat)
        gfxIcon(37, y, CV_ICON);

      gfxStartCursor(56, y);
      gfxPrint(start_beat_cv);
      gfxEndCursor(cursor == START_BEAT_CV, false, start_beat_cv.InputName(), "Start CV");

      y += 10;
      gfxIcon(1, y, LOOP_ICON);
      gfxStartCursor(11, y);
      graphics.printf("%4u", loop_length);
      gfxEndCursor(cursor == LOOP_LENGTH, "LoopBeats");

      gfxIcon(56, y, loop_on ? CHECK_ON_ICON : CHECK_OFF_ICON);
      if (cursor == LOOP_ENABLE)
        gfxIcon(47, y, RIGHT_ICON, true);
    }

    gfxDisplayInputMapEditor();
  }

  void AuxButton() {
    if (EditMode() && cursor == FILTER_PARAM) {
      filter_on = !filter_on;
      SetTimedLabel(filter_on ? "Filt On" : "Filt Off");
    } else if (EditMode() && cursor == PLAYRATE) {
      tempo_sync ^= 1;
      SetTimedLabel(tempo_sync ? "Sync On" : "Sync Off");
    } else {
      if (file_select_sh) SampleFileSelect(false);
      ToggleFilePlayer();
    }
  }
  void OnButtonPress() {
    if (CheckEditInputMapPress(
          cursor,
          IndexedInput(FILE_NUM_CV, file_select_cv),
          IndexedInput(PLAYSTOP_GATE_CV, playstop_cv),
          IndexedInput(FILTER_CV, djfilter_cv),
          IndexedInput(LEVEL_CV, level_cv),
          IndexedInput(PLAYRATE_CV, playrate_cv),
          IndexedInput(START_BEAT_CV, start_beat_cv)
    )) return;

    if (LOOP_ENABLE == cursor) {
      syncloopstart = true;
      go_time = false;
      SetTimedLabel("Loop Wait");
    } else if (PLAYSTOP_RETRIG == cursor) {
      playstop_retrig = !playstop_retrig;
      SetTimedLabel(playstop_retrig ? "Retrig" : "Play/Stop");
    } else if (FILE_SH == cursor) {
      file_select_sh = !file_select_sh;
      SetTimedLabel(file_select_sh ? "File S&H" : "File Live");
    } else {
      CursorToggle();
      if (cursor == FILE_NUM && EditMode() &&
          load_error_label && !wavplayer_reload)
        SetTimedLabel(load_error_label);
    }
  };
  void OnEncoderMove(int direction) {
    if (!EditMode()) {
      MoveCursor(cursor, direction, NUM_PARAMS - 1);
      return;
    }
    ClearTimedLabel();
    if(EditSelectedInputMap(direction)) return;
    switch (cursor) {
      case FILE_NUM:
        ChangeToFile(int(wavplayer_select) + direction);
        file_select_last = file_select_mod = wavplayer_select;
        break;
      case FILE_NUM_CV:
        file_select_cv.ChangeSource(direction);
        break;
      case PLAYSTOP_GATE_CV:
        playstop_cv.ChangeSource(direction);
        break;
      case FILTER_PARAM:
        filter_on = true;
        djfilter = constrain(djfilter + direction, -63, 63);
        break;
      case FILTER_CV:
        djfilter_cv.ChangeSource(direction);
        break;
      case LEVEL:
        level = constrain(level + direction, -90, 90);
        break;
      case LEVEL_CV:
        level_cv.ChangeSource(direction);
        break;
      case PLAYRATE:
        playrate = constrain(playrate + direction, -200, 200);
        break;
      case PLAYRATE_CV:
        playrate_cv.ChangeSource(direction);
        break;
      case START_BEAT:
        start_beat = constrain(start_beat + direction, 0, 999);
        break;
      case START_BEAT_CV:
        start_beat_cv.ChangeSource(direction);
        break;
      case LOOP_LENGTH:
        loop_length = constrain(loop_length + direction, 0, 128);
        break;
      default: break;
    }
  }

  void OnDataRequest(std::array<uint64_t, CONFIG_SIZE>& data) override {
    // STOP playback to avoid SD card hangup on preset save
    wavplayer.stop();
    uint16_t dummy = 0;
    uint8_t oldfilenum = 0;
    data[0] = PackPackables(level, level_cv, uint8_t(tempo_sync), playrate_cv, oldfilenum, djfilter);
    data[1] = PackPackables(playrate, djfilter_cv, dummy, loop_length);
    data[2] = PackPackables(start_beat, start_beat_cv, playstop_cv);
    data[3] = PackPackables(wavplayer_select, file_select_cv, file_select_sh, playstop_retrig);
  }
  void OnDataReceive(const std::array<uint64_t, CONFIG_SIZE>& data) override {
    // jeez this is a mess... maybe let's start over soon
    int8_t old_playrate;
    uint8_t oldfilenum;
    uint16_t dummy = 0;
    UnpackPackables(data[0], level, level_cv, old_playrate, playrate_cv, oldfilenum, djfilter);
    UnpackPackables(data[1], playrate, djfilter_cv, dummy, loop_length);
    UnpackPackables(data[2], start_beat, start_beat_cv, playstop_cv);
    UnpackPackables(data[3], wavplayer_select, file_select_cv, file_select_sh, playstop_retrig);
    if (playrate == 0) playrate = old_playrate;
    tempo_sync = (old_playrate != 0);
    if (loop_length == 0) loop_length = 8;
    if (dummy) playstop_cv.Unpack(dummy);

    ChangeToFile(oldfilenum? oldfilenum : wavplayer_select);
    file_select_last = file_select_mod = wavplayer_select;
  }

protected:
  void SetHelp() override {}

private:
  enum WAVCursor {
    FILE_NUM,
    FILE_NUM_CV,
    FILE_SH,
    PLAYSTOP_RETRIG,
    PLAYSTOP_GATE_CV,
    FILTER_PARAM,
    FILTER_CV,
    LEVEL,
    LEVEL_CV,
    PLAYRATE,
    PLAYRATE_CV,
    START_BEAT,
    START_BEAT_CV,
    LOOP_LENGTH,
    LOOP_ENABLE,

    NUM_PARAMS
  };

  char titlestat[10] = "WavPlay  ";

  int cursor = 0;
  int8_t level = -3; // dB
  int8_t djfilter = 0; // positive is hi-pass, negative low-pass
  int8_t djfilter_mod = 0; // for display
  CVInputMap djfilter_cv;
  // flags
  bool lowcut = false;
  bool filter_on = false;
  bool tempo_sync = true;

  bool playstop_retrig = true;
  DigitalInputMap playstop_cv;
  CVInputMap level_cv;
  int16_t playrate = 100; // TODO: we need 9 bits for +/-200%
  CVInputMap playrate_cv;
  // signals from ISR->loop
  bool go_time = false;
  bool sync_trig = false;
  bool retrig = false;

  // todo: the player is still int16
  AudioPlaySdResmp      wavplayer;
  AudioConvertI16toF32Multi<STEREO> converter;
  AudioFilterStateVariable2F32 hpfilter[2];
  AudioMixer4_F32       mixer[2];

  // SD player vars, copied from other dev branch
  bool wavplayer_reload = true;
  bool wavplayer_playtrig = false;
  volatile bool stop_requested = false;
  bool wavplayer_ready = false;
  const char* load_error_label = nullptr;

  void ReportLoadError(newdigate::PlaybackLoadError error) {
    const char* label = newdigate::playbackLoadErrorLabel(error);
    if (label == load_error_label) return;
    if (label) SetTimedLabel(label);
    else if (enc_edit[hemisphere].timed_label == load_error_label)
      ClearTimedLabel();
    load_error_label = label;
  }
  uint16_t wavplayer_select = 1;
  uint16_t start_beat = 0;
  uint16_t start_beat_mod = 0;
  uint8_t loop_length = 8;
  uint8_t loop_count = 0;
  bool loop_on = false;
  bool syncloopstart = false;

  CVInputMap start_beat_cv;
  CVInputMap file_select_cv;
  uint16_t file_select_mod = 1;
  uint16_t file_select_last = 1;
  bool file_select_sh = false; // S&H: sample file-select CV on play trigger instead of live

  // SD file player functions
  void FileLoad() {
    char filename[] = "000.WAV";
    filename[0] += file_select_mod / 100;
    filename[1] += file_select_mod / 10 % 10;
    filename[2] += file_select_mod % 10;
    loop_on = false;
    loop_count = 0;
    wavplayer.setPlayStart(play_start_sample);
    // A new file selection may fail with the same error as the last one.
    ReportLoadError(newdigate::PlaybackLoadError::None);
    wavplayer_ready = wavplayer.playWav(filename);
    ReportLoadError(wavplayer.getLoadError());
  }
  void StartPlaying() {
    wavplayer_playtrig = true;
    go_time = false;
  }
  bool FileIsPlaying() {
    return wavplayer.isPlaying();
  }
  void ToggleFilePlayer() {
    if (wavplayer.isPlaying() || wavplayer_playtrig) {
      // stop() reloads SD buffers; perform it in mainloop().
      stop_requested = true;
    } else if (SDcard_Ready) {
      if (file_select_sh) SampleFileSelect(false);
      StartPlaying();
    }
  }
  void ToggleLoop() {
    if (loop_length && !loop_on) {
      const uint32_t start = wavplayer.isPlaying() ?
                    wavplayer.getPosition() : 0;
      wavplayer.setLoopStart( start );
      wavplayer.setPlayStart(play_start_loop);
      if (wavplayer.available())
        wavplayer.retrigger();
      loop_on = true;
      loop_count = 0;
    } else {
      //wavplayer.setPlayStart(play_start_sample);
      loop_on = false;
    }
  }

  static constexpr int FILTER_MAX = (60 << 7); // 5V ~ 14.4khz
  void SetFilter(int scalar) {
    lowcut = (scalar < 0);
    if (scalar < 2 && scalar > -2) {
      for (int ch = 0; ch < Channels(); ++ch) {
        hpfilter[ch].frequency(0);
      }
      return;
    }

    float freq = scalar * FILTER_MAX / 64;
    if (lowcut)
      freq = (FILTER_MAX - abs(freq)) / 64;
    else
      freq = abs(freq) / 64;
    freq *= freq;

    for (int ch = 0; ch < Channels(); ++ch) {
      hpfilter[ch].frequency(freq);
    }
  }

  // Sample file-select CV; reload only on actual change. Old presets unpack
  // file_select_sh as false (live mode), preserving prior behavior.
  void SampleFileSelect(bool restart_if_playing) {
    uint16_t sampled = constrain(int(wavplayer_select) + file_select_cv.SemitoneIn(), 0, 999);
    if (sampled != file_select_last) {
      file_select_mod = file_select_last = sampled;
      wavplayer_reload = true;
      if (restart_if_playing && wavplayer.isPlaying()) StartPlaying();
    }
  }
  void ChangeToFile(int select) {
    wavplayer_select = (uint16_t)constrain(select, 0, 999);
    wavplayer_reload = true;
    if (wavplayer.isPlaying()) {
      StartPlaying();
    }
  }
  uint16_t GetFileNum() {
    return file_select_mod;
  }
  uint32_t GetFileTime() {
    return wavplayer.positionMillis();
  }
  float GetFileBPM() {
    return wavplayer.getBPM();
  }
  void FileMatchTempo(float rate) {
    const float bpm = wavplayer.getBPM();
    if (bpm > 0.0f) {
      const float target = HS::clock_m.GetTempoFloat() * rate;
      wavplayer.matchTempo(constrain(target, -2.0f * bpm, 2.0f * bpm));
    } else {
      FileRate(rate);
    }
  }
  void FileLevel(float lvl) {
    bool dry = (djfilter_mod < 2 && djfilter_mod > -2);
    for (int ch = 0; ch < Channels(); ++ch) {
      mixer[ch].gain(0, lvl * dry);
      mixer[ch].gain(1, lvl * (1-lowcut) * (1-dry));
      mixer[ch].gain(2, lvl * lowcut * (1-dry));
    }
  }
  void FileRate(float rate) {
    // bipolar CV has +/- 50% pitch bend
    wavplayer.setPlaybackRate(rate);
  }
};
