#pragma once

#include "../src/Audio/filter_variable2.h"
#include "../AudioIO.h"
#include <FS.h>
#include "../HSUtils.h"
#include "../HemisphereAudioApplet.h"
#include "../dsputils_arm.h"
#include "../Audio/AudioMixer.h"
#include "../Audio/AudioPassthrough.h"
#include "../Audio/AudioVCA.h"
#include "../Audio/InterpolatingStream.h"

// hacks to effectively rewrite part of the applet boilerplate,
// making names and icons static
#define applet_name applet_name() const final { return applet_name_(); } \
  static constexpr const char* applet_name_

#define applet_icon applet_icon() const final { return applet_icon_(); } \
  static constexpr const uint8_t* applet_icon_

// actual applets
#include "CrosspanApplet.h"
#include "DelayApplet.h"
#include "DynamicsApplet.h"
#include "FilterFolderApplet.h"
#include "InputApplet.h"
#include "LooperApplet.h"
#include "LadderApplet.h"
#include "MidSideApplet.h"
// #include "OscApplet.h"
#include "PassthruApplet.h"
#include "UpsampledApplet.h"
#include "VCAApplet.h"
#include "WAVPlayerApplet.h"
//#include "OneShotPlayerApplet.h"
// #include "HandSawApplet.h"
// #include "FreeverbApplet.h"
// #include "SamverbApplet.h"
#include "PhaserApplet.h"
#include "ThreeBandz.h"
#include "TuneTrackerApplet.h"
#include "FMDrumApplet.h"
#include "GlitchApplet.h"
#include "GritApplet.h"
// #include "Misty.h"
// #include "AdvKrpsStrngApplet.h"
// #include "ModalResonatorApplet.h"
#include "WAVRecorderApplet.h"
#include "WTVCOApplet.h"
// #include "HarmOscApplet.h"
//#include "AbyssApplet.h"
//#include "AnimorfApplet.h"
#include "CloudverbApplet.h"
#include "LimiterApplet.h"
// #include "VoiceApplet.h"
#include "BraidsVoiceApplet.h"
// #include "CoralVoiceApplet.h"


#undef applet_name
#undef applet_icon

const size_t NUM_SLOTS = 5;

// Factory<AudioEffectReverbSchroederF32, 8> HemisphereAudioApplet::bung_factory;
// Factory<AudioEffectFreeverbF32, 8> HemisphereAudioApplet::verb_factory;
Factory<AudioEffectDynamicsF32, 20> HemisphereAudioApplet::compressor_f32_factory;

// TODO: categories
constexpr Registry mono_applets = Registry<HemisphereAudioApplet, NUM_SLOTS * 2
    , DeclareFancyApplet<PassthruApplet>
    , DeclareFancyApplet<InputApplet>
    , DeclareFancyApplet<UpsampledApplet>
    // , DeclareFancyApplet<VoiceApplet>
    , DeclareFancyApplet<BraidsVoiceApplet>
    , DeclareFancyApplet<CloudverbApplet>
    , DeclareFancyApplet<LooperApplet>
    // , DeclareFancyApplet<OscApplet>
    // , DeclareFancyApplet<HandSawApplet>
    // , DeclareFancyApplet<HarmOscApplet>
    , DeclareFancyApplet<FMDrumApplet>
    , DeclareFancyApplet<WavPlayerApplet>
    // , DeclareFancyApplet<OneShotPlayerApplet>
    , DeclareFancyApplet<VcaApplet>
    , DeclareFancyApplet<LadderApplet>
    , DeclareFancyApplet<FilterFolderApplet>
    , DeclareFancyApplet<DelayApplet>
    //, DeclareFancyApplet<AbyssApplet>
    // , DeclareFancyApplet<AnimorfApplet>
    , DeclareFancyApplet<PhazerApplet>
    // , DeclareFancyApplet<ReverbApplet>
    // , DeclareFancyApplet<BungverbApplet>
    , DeclareFancyApplet<DynamicsApplet>
    , DeclareFancyApplet<ThreeBandzApplet>
    , DeclareFancyApplet<LimiterApplet>
    , DeclareFancyApplet<TuneTrackerApplet>
    , DeclareFancyApplet<GlitchApplet>
    , DeclareFancyApplet<GritApplet>
    // , DeclareFancyApplet<MistyApplet>
    // , DeclareFancyApplet<AdvKrpsStrngApplet>
    , DeclareFancyApplet<WTVCOApplet>
    // , DeclareFancyApplet<ModalResonatorApplet>
#ifndef AUDIO_INTERFACE
    , DeclareFancyApplet<WavRecorderApplet>
#endif
>{};

constexpr Registry stereo_applets = Registry<HemisphereAudioApplet, NUM_SLOTS
  , DeclareFancyApplet<PassthruApplet>
  , DeclareFancyApplet<InputApplet>
  , DeclareFancyApplet<UpsampledApplet>
  , DeclareFancyApplet<CrosspanApplet>
  , DeclareFancyApplet<MidSideApplet>
  , DeclareFancyApplet<VcaApplet>
  , DeclareFancyApplet<DynamicsApplet>
  , DeclareFancyApplet<ThreeBandzApplet>
  , DeclareFancyApplet<LimiterApplet>
  , DeclareFancyApplet<DelayApplet>
  , DeclareFancyApplet<CloudverbApplet>
  //, DeclareFancyApplet<AbyssApplet>
  // , DeclareFancyApplet<AnimorfApplet>
  , DeclareFancyApplet<LadderApplet>
  , DeclareFancyApplet<FilterFolderApplet>
  , DeclareFancyApplet<WavPlayerApplet>
  // , DeclareFancyApplet<OneShotPlayerApplet>
  // , DeclareFancyApplet<ModalResonatorApplet>
#ifndef AUDIO_INTERFACE
  , DeclareFancyApplet<WavRecorderApplet>
#endif
  , DeclareFancyApplet<LooperApplet>
>{};

static constexpr auto mono_appletIds = mono_applets.getIds();
constexpr int MONO_POOL_SIZE = mono_appletIds.size();

static constexpr auto stereo_appletIds = stereo_applets.getIds();
constexpr int STEREO_POOL_SIZE = stereo_appletIds.size();

#include "../AudioAppletSubapp.h"

AudioAppletSubapp<NUM_SLOTS, MONO_POOL_SIZE, STEREO_POOL_SIZE, decltype(mono_applets), decltype(stereo_applets)> audio_app(
  mono_applets, stereo_applets
);
