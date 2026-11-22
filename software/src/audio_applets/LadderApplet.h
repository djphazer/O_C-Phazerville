#pragma once

// F32-native: the ladder filter model (already float inside) now gets float32
// blocks in and out, so filtered audio never quantizes to int16 within the
// applet; the chain still sees int16 via the HemisphereAudioAppletF32 edge
// adapters.

#include "../Audio/filter_ladder_F32.h"

class LadderApplet : public HemisphereAudioAppletF32 {
public:

  const char* applet_name() {
    return "LadderLPF";
  }

  void Start() {
    for (int i = 0; i < Channels(); i++) {
      PatchCableF32(InputF32(), i, filters[i], 0);
      PatchCableF32(filters[i], 0, OutputF32(), i);
    }
  }

  void Controller() {
    for (int i = 0; i < Channels(); i++) {
      filters[i].frequency(PitchToRatio(pitch + pitch_cv.In() + pitch_cv2.In()) * C3);
      filters[i].resonance(0.01f * res + res_cv.InF() + res_cv2.InF());
      filters[i].inputDrive(0.01f * gain + gain_cv.InF() + gain_cv2.InF());
      filters[i].passbandGain(0.01f * pb_gain);
    }
  }

  void View() override {
    const int label_x = 1;
    gfxStartCursor(label_x, 15);
    gfxPrintPitchHz(pitch);
    gfxEndCursor(cursor == 0);
    gfxStartCursor();
    gfxPrint(pitch_cv);
    gfxEndCursor(cursor == 1, false, pitch_cv.InputName());
    gfxStartCursor();
    gfxPrint(pitch_cv2);
    gfxEndCursor(cursor == 2, false, pitch_cv2.InputName());

    gfxPrint(label_x, 25, "Res");
    gfxStartCursor(21, 25);
    graphics.printf("%3d%%", res);
    gfxEndCursor(cursor == 3);
    gfxStartCursor(46, 25);
    gfxPrint(res_cv);
    gfxEndCursor(cursor == 4, false, res_cv.InputName());
    gfxStartCursor(54, 25);
    gfxPrint(res_cv2);
    gfxEndCursor(cursor == 5, false, res_cv2.InputName());

    gfxPrint(label_x, 35, "Drv");
    gfxStartCursor(21, 35);
    graphics.printf("%3d%%", gain);
    gfxEndCursor(cursor == 6);
    gfxStartCursor(46, 35);
    gfxPrint(gain_cv);
    gfxEndCursor(cursor == 7, false, gain_cv.InputName());
    gfxStartCursor(54, 35);
    gfxPrint(gain_cv2);
    gfxEndCursor(cursor == 8, false, gain_cv2.InputName());

    gfxPrint(label_x, 45, "PBG: ");
    gfxStartCursor();
    graphics.printf("%3d", pb_gain);
    gfxEndCursor(cursor == 9);

    gfxDisplayInputMapEditor();
  }

  void OnButtonPress() override {
    if (CheckEditInputMapPress(
          cursor,
          IndexedInput(1, pitch_cv),
          IndexedInput(2, pitch_cv2),
          IndexedInput(4, res_cv),
          IndexedInput(5, res_cv2),
          IndexedInput(7, gain_cv),
          IndexedInput(8, gain_cv2)
        ))
      return;
    CursorToggle();
  }

  void OnEncoderMove(int direction) override {
    if (!EditMode()) {
      MoveCursor(cursor, direction, 9);
      return;
    }
    if(EditSelectedInputMap(direction)) return;
    switch (cursor) {
      case 0:
        pitch = constrain(pitch + direction * 16, -8 * 12 * 128, 8 * 12 * 128);
        break;
      case 1:
        pitch_cv.ChangeSource(direction);
        break;
      case 2:
        pitch_cv2.ChangeSource(direction);
        break;
      case 3:
        res = constrain(res + direction, 0, 180);
        break;
      case 4:
        res_cv.ChangeSource(direction);
        break;
      case 5:
        res_cv2.ChangeSource(direction);
        break;
      case 6:
        gain = constrain(gain + direction, 0, 400);
        break;
      case 7:
        gain_cv.ChangeSource(direction);
        break;
      case 8:
        gain_cv2.ChangeSource(direction);
        break;
      case 9:
        pb_gain = constrain(pb_gain + direction, 0, 50);
        break;
    }
  }

  void OnDataRequest(std::array<uint64_t, CONFIG_SIZE>& data) {
    data[0] = PackPackables(pitch, res, gain, pb_gain);
    data[1] = PackPackables(pitch_cv, res_cv, gain_cv, pitch_cv2);
    data[2] = PackPackables(res_cv2, gain_cv2);
  }

  void OnDataReceive(const std::array<uint64_t, CONFIG_SIZE>& data) {
    UnpackPackables(data[0], pitch, res, gain, pb_gain);
    UnpackPackables(data[1], pitch_cv, res_cv, gain_cv, pitch_cv2);
    UnpackPackables(data[2], res_cv2, gain_cv2);
  }

protected:
  void SetHelp() override {}

private:
  int8_t cursor = 0;
  int16_t pitch = 1 * 12 * 128; // C4
  int16_t res = 0;
  int16_t gain = 100;
  int16_t pb_gain = 50;
  CVInputMap pitch_cv;
  CVInputMap pitch_cv2;
  CVInputMap res_cv;
  CVInputMap res_cv2;
  CVInputMap gain_cv;
  CVInputMap gain_cv2;

  std::array<AudioFilterLadderF32, STEREO> filters;
};
