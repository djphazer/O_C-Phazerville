#pragma once
#include <new>

#include "HemisphereApplet.h"
#include "dsputils.h"
#include "Audio/effect_reverb_schroeder_F32.h"
#include "Audio/effect_freeverb_F32.h"
#include "Audio/effect_dynamics_F32.h"
#include "f32/AudioStream_F32.h"
#include "src/Audio/effect_dynamics.h"
#include <AudioStream.h>
#include "Audio/AudioPassthrough.h"

enum AudioChannels : uint8_t {
  NONE,
  MONO,
  STEREO,
};

class HemisphereAudioApplet : public HemisphereApplet {
public:
  static Factory<AudioEffectReverbSchroederF32, 8> bung_factory;
  static Factory<AudioEffectFreeverbF32, 8> verb_factory;
  static Factory<AudioEffectDynamicsF32, 20> compressor_f32_factory;

  static const uint_fast8_t CONFIG_SIZE = 4;
  static const uint_fast8_t MAX_CABLES = 32;

  // -90 = 15bits of depth so no point in going lower
  static const int LVL_MIN_DB = -90;
  static const int LVL_MAX_DB = 90;

  AudioChannels channels = AudioChannels::NONE;
  void SetChannels(AudioChannels ch) { channels = ch; }
  const AudioChannels Channels() const { return channels; }

  AudioConnection_F32* cables_f32 = nullptr;
  size_t cable_f32_count = 0;
  AudioConnection* cables = nullptr;
  size_t cable_count;

  size_t slot_index = 0;
  void SetSlot(size_t slot) {
    slot_index = slot;
  }

  // If applet_name() can return different things at different times, you
  // *must* override this or saving and loading won't work!
  virtual const uint64_t applet_id() {
    return strhash(applet_name());
  };

  virtual AudioStream_F32& InputStream() = 0;
  virtual AudioStream_F32& OutputStream() = 0;
  virtual AudioStream_F32& InputF32() = 0;
  virtual AudioStream_F32& OutputF32() = 0;

  virtual void mainloop() {}

  virtual void OnDataReceive(uint64_t data) {
    SERIAL_PRINTLN(
      "Warning: default OnDataReceive() called; either override this or OnDataReceive(const std::<array<uint64_t, CONFIG_SIZE>& data)"
    );
  }
  virtual uint64_t OnDataRequest() {
    SERIAL_PRINTLN(
      "Warning: default OnDataRequest() called; either override this or OnDataRequest(std::<array<uint64_t, CONFIG_SIZE>& data)"
    );
    return 0;
  }
  virtual void OnDataReceive(const std::array<uint64_t, CONFIG_SIZE>& data) {
    OnDataReceive(data[0]);
  }
  virtual void OnDataRequest(std::array<uint64_t, CONFIG_SIZE>& data) {
    data[0] = OnDataRequest();
    data[1] = 0;
    data[2] = 0;
    data[3] = 0;
  }

  virtual void Unload() override {
    // always all restart, so virtual PatchCable's can be reconnected
    AllowRestart();
  }

  // call this from Start() to connect objects together
  void PatchCable(AudioStream &source, uint8_t s_ch, AudioStream &dest, uint8_t d_ch) {
    if (!cables) cables = OC::CORE::Allocate<AudioConnection>(MAX_CABLES);
    if (!cables || cable_count >= MAX_CABLES) {
      HS::PokePopup(HS::MESSAGE_POPUP, "AUDIO MAXED!!");
      return;
    }
    cables[cable_count++].connect(source, s_ch, dest, d_ch);
  }
  void PatchCableF32(AudioStream_F32& source, uint8_t s_ch, AudioStream_F32& dest, uint8_t d_ch) {
    if (!cables_f32) cables_f32 = OC::CORE::Allocate<AudioConnection_F32>(MAX_CABLES);
    if (!cables_f32 || cable_f32_count >= MAX_CABLES) {
      HS::PokePopup(HS::MESSAGE_POPUP, "AUDIO MAXED!!");
      return;
    }
    cables_f32[cable_f32_count++].connect(source, s_ch, dest, d_ch);
  }

  AudioEffectReverbSchroederF32 *GetBungverb() {
    auto* verb = bung_factory.get();
    if (verb && !verb->begin()) {
      bung_factory.release(verb);
      return nullptr;
    }
    return verb;
  }
  void ReleaseBungverb(AudioEffectReverbSchroederF32* verb) {
    verb->end();
    bung_factory.release(verb);
  }

  AudioEffectFreeverbF32 *GetFreeverb() {
    return verb_factory.get();
  }
  void ReleaseFreeverb(AudioEffectFreeverbF32* verb) {
    verb_factory.release(verb);
  }

  AudioEffectDynamicsF32 *GetCompF32() {
    return compressor_f32_factory.get();
  }
  void ReleaseCompF32(AudioEffectDynamicsF32* comp) {
    compressor_f32_factory.release(comp);
  }

  virtual void Disconnect() {
    for (size_t i = 0; i < cable_count; ++i) {
      cables[i].disconnect();
    }
    cable_count = 0;

    for (size_t i = 0; i < cable_f32_count; ++i) {
      cables_f32[i].disconnect();
    }
    cable_f32_count = 0;
  }

  void gfxPrintTuningIndicator(int16_t pitch) {
    // TODO this assumes pitch = C, which might not be true for some applets
    int semitone = pitch / 128;
    int offset = pitch - semitone * 128;
    if (offset >= 64) {
      offset = offset - 128;
      semitone++;
    }
    semitone = ((semitone % 12) + 12) % 12;
    int y = gfxGetPrintPosY();
    int x = gfxGetPrintPosX();
    gfxPos(x + 1, y);
    gfxPrintIcon(NOTE_NAMES + semitone * 8, 9);
    int pxOffset = 7 - (offset / 16 + 4);
    if (offset == 0) gfxInvert(x, y, 10, 8);
    else gfxDottedLine(x, y + pxOffset, x + 10, y + pxOffset);
  }

  void gfxPrintPitchHz(int16_t pitch, float base_freq = C3) {
    float freq = PitchToRatio(pitch) * base_freq;
    int shiftedFreq = static_cast<int>(roundf(freq * 10));
    int int_part = shiftedFreq / 10;
    int dec = shiftedFreq % 10;
    if (int_part > 9999) graphics.printf("%6d", int_part);
    else graphics.printf("%4d.%01d", int_part, dec);
    gfxPrintIcon(HZ_ICON);
  }

  void gfxPrintDb(int db) {
    if (db < LVL_MIN_DB) gfxPrint("   - ");
    else graphics.printf("%3ddB", db);
  }
};

// I'm making this always Stereo.
// Extra channels won't be processed if not connected with PatchCable's
class HemisphereAudioAppletF32 : public HemisphereAudioApplet {
private:
  // Objects update in construction order; the output stream and adapter are built
  // on first use (after the applet's DSP) so they don't receive a block late.
  AudioPassthroughF32<STEREO> input_stream;
  alignas(AudioPassthroughF32<STEREO>) uint8_t output_storage[sizeof(AudioPassthroughF32<STEREO>)];
  AudioPassthroughF32<STEREO>* output_stream = nullptr;

  // todo: get rid of converters when everything is refactored
  alignas(AudioConvertI16toF32Multi<STEREO>) uint8_t adapter_storage[sizeof(AudioConvertI16toF32Multi<STEREO>)];
  AudioConvertI16toF32Multi<STEREO>* output_adapter = nullptr;
  AudioConvertF32toI16Multi<STEREO> input_adapter;
  // applets are responsible for connecting F32 streams to converters

public:
  AudioStream_F32& InputStream() {
    return input_adapter;
  }
  AudioStream_F32& OutputStream() {
    if (!output_adapter) output_adapter = new (adapter_storage) AudioConvertI16toF32Multi<STEREO>();
    return *output_adapter;
  }
  AudioStream_F32& InputF32() {
    return input_stream;
  }
  AudioStream_F32& OutputF32() {
    // never destroyed: applets live for the whole run
    if (!output_stream) output_stream = new (output_storage) AudioPassthroughF32<STEREO>();
    return *output_stream;
  }
};
