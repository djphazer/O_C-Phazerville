#pragma once

// Categories*:
// 0x01 = Modulator
// 0x02 = Sequencer
// 0x04 = Clocking
// 0x08 = Quantizer
// 0x10 = Utility
// 0x20 = MIDI
// 0x40 = Logic
// 0x80 = Other
//
// * Category filtering is deprecated at 1.8, but I'm leaving the per-applet categorization
// alone to avoid breaking forked codebases by other developers.

#include "applets/ADSREG.h"
#include "applets/ADEG.h"
#include "applets/ASR.h"
#include "applets/AttenuateOffset.h"
#include "applets/Binary.h"
#include "applets/BootsNCat.h"
#include "applets/Brancher.h"
#include "applets/BugCrack.h"
#include "applets/Burst.h"
#include "applets/Button.h"
#include "applets/BitBeat.h"
#include "applets/Cumulus.h"
#include "applets/CVRecV2.h"
#include "applets/Calculate.h"
#include "applets/Calibr8.h"
#include "applets/Carpeggio.h"
#include "applets/Chordinator.h"
#include "applets/ClockDivider.h"
#include "applets/ClkToGate.h"
#include "applets/ClockSetup.h"
#include "applets/ClockSkip.h"
#include "applets/Combin8.h"
#include "applets/Compare.h"
#include "applets/DivSeq.h"
#include "applets/DivSeq10.h"
#include "applets/DrumMap.h"
#include "applets/DualQuant.h"
#include "applets/OffsetQuant.h"
#include "applets/TwoRings.h"
#include "applets/DuoTET.h"
#include "applets/EbbAndLfo.h"
#include "applets/EnigmaJr.h"
#include "applets/EnsOscKey.h"
#include "applets/EnvFollow.h"
#include "applets/EnvSeq.h"
#include "applets/EuclidX.h"
#include "applets/GameOfLife.h"
#include "applets/GateDelay.h"
#include "applets/GatedVCA.h"
#include "applets/DrLoFi.h"
#include "applets/Logic.h"
#include "applets/LowerRenz.h"
#include "applets/Metronome.h"
#include "applets/MidiLoop.h"
#include "applets/MultiScale.h"
#include "applets/Palimpsest.h"
#include "applets/Panner.h"
#include "applets/Pigeons.h"
#include "applets/PolyDiv.h"
#include "applets/ProbabilityDivider.h"
#include "applets/ProbabilityMelody.h"
#include "applets/Relabi.h"
#include "applets/ResetClock.h"
#include "applets/RndWalk.h"
#include "applets/RunglBook.h"
#include "applets/ScaleDuet.h"
#include "applets/SeQuant.h"
#include "applets/Schmitt.h"
#include "applets/Scope.h"
#include "applets/SequenceX.h"
#include "applets/Seq32.h"
#include "applets/SeqPlay7.h"
#include "applets/ShiftGate.h"
#include "applets/ShiftReg.h"
#include "applets/Shredder.h"
#include "applets/Shuffle.h"
#include "applets/Slew.h"
#include "applets/Squanch.h"
#include "applets/Stairs.h"
#include "applets/Strum.h"
#include "applets/Switch.h"
#include "applets/SwitchSeq.h"
#include "applets/TB3PO.h"
#include "applets/TLNeuron.h"
#include "applets/Trending.h"
#include "applets/TrigSeq.h"
#include "applets/TrigSeq16.h"
#include "applets/Tuner.h"
#include "applets/VectorEG.h"
#include "applets/VectorLFO.h"
#include "applets/VectorMod.h"
#include "applets/VectorMorph.h"
#include "applets/Voltage.h"
#ifdef APPLETS_CRAZYTOWN
#include "applets/WTVCO.h"
#endif
#include "applets/Xfader.h"
#include "applets/hMIDIIn.h"
#include "applets/hMIDIOut.h"
#include "applets/Ponglet.h"
#include "applets/MarkoV.h"
#include "applets/MarkovPerc.h"
#include "applets/EuclidO.h"
#include "applets/TruthCat3.h"
#include "applets/TruthCat4.h"
#include "applets/CVSeq.h"
#include "applets/MiniArp.h"

template<class A>
struct DeclareApplet {
  const int id;
  const uint8_t categories;
};

template <class... AppletClasses> struct AppletRegistry {
  // Must be static or template specialization stick around. Must be inline or
  // you get linker errors.
  inline static std::tuple<AppletClasses...> pool[APPLET_SLOTS];
  std::array<Applet, sizeof...(AppletClasses)> applets;

  // Constructor *must* be constexpr or all the template specializations will
  // cause code and memory size to increase
  constexpr AppletRegistry(DeclareApplet<AppletClasses>... applets)
      : applets{Applet{applets.id, applets.categories,
                       PtrArray<AppletClasses, APPLET_SLOTS>()}...} {}

private:
  template <class C, size_t N, size_t... Is>
  static constexpr std::array<HemisphereApplet *, sizeof...(Is)>
  PtrArray(std::index_sequence<Is...>) {
    return std::array<HemisphereApplet *, sizeof...(Is)>{&std::get<C>(pool[Is])...};
  }

  template <class C, size_t N>
  static constexpr std::array<HemisphereApplet *, N> PtrArray() {
    return PtrArray<C, N>(std::make_index_sequence<N>());
  }
};

AppletRegistry reg{
    // universal test applet :)
    DeclareApplet<Ponglet>{99, 0x00},

  /* Well, we can't have it all.
   * So pick a bundle or two.
   */

#ifdef PEWPEWPEW
    // Phazer's choice
    DeclareApplet<hMIDIIn>{150, 0x20},
    DeclareApplet<hMIDIOut>{27, 0x20},

    DeclareApplet<BugCrack>{51, 0x80},
    DeclareApplet<DrLoFi>{16, 0x80},

    DeclareApplet<Burst>{31, 0x04},
    DeclareApplet<ClockDivider>{6, 0x04},
    DeclareApplet<ClkToGate>{78, 0x04},
    DeclareApplet<DivSeq>{68, 0x06},
    DeclareApplet<DivSeq10>{80, 0x06},
    DeclareApplet<DrumMap>{57, 0x02},
    DeclareApplet<EuclidX>{15, 0x02},
    DeclareApplet<MarkoV>{98, 0x00},
    DeclareApplet<MarkovPerc>{97, 0x00},
    DeclareApplet<MiniArp>{92, 0x00},
    DeclareApplet<Pigeons>{71, 0x02},
    DeclareApplet<PolyDiv>{72, 0x06},
    DeclareApplet<ProbabilityDivider>{59, 0x04},
    DeclareApplet<ProbabilityMelody>{62, 0x04},
    DeclareApplet<SequenceX>{14, 0x02},
    DeclareApplet<Shredder>{58, 0x01},
    DeclareApplet<Strum>{74, 0x08},
    DeclareApplet<TwoRings>{18, 0x02},
    DeclareApplet<TB_3PO>{60, 0x02},
    DeclareApplet<Squanch>{46, 0x08},

    DeclareApplet<ADSREG>{8, 0x01},
    DeclareApplet<ADEG>{34, 0x01},
    DeclareApplet<EbbAndLfo>{7, 0x01},
    DeclareApplet<EnvSeq>{91, 0x02},
    DeclareApplet<Relabi>{89, 0x01},
    DeclareApplet<RndWalk>{69, 0x01},
    DeclareApplet<Stairs>{61, 0x01},
    DeclareApplet<VectorEG>{52, 0x01},
    DeclareApplet<VectorLFO>{49, 0x01},
    DeclareApplet<VectorMorph>{54, 0x01},

    DeclareApplet<AttenuateOffset>{56, 0x10},
    DeclareApplet<Brancher>{4, 0x14},
    DeclareApplet<Button>{65, 0x10},
    DeclareApplet<Calculate>{12, 0x10},
    DeclareApplet<Cumulus>{5, 0x40},
    DeclareApplet<EnvFollow>{42, 0x11},
    DeclareApplet<Metronome>{50, 0x04},
    DeclareApplet<Schmitt>{40, 0x40},
    DeclareApplet<Scope>{23, 0x80},
    DeclareApplet<Slew>{19, 0x01},
    DeclareApplet<Voltage>{43, 0x10},
    DeclareApplet<Xfader>{33, 0x10},
#else
#ifdef APPLETS_SEQUENCING
    DeclareApplet<ASR>{47, 0x09},
    DeclareApplet<Burst>{31, 0x04},
    DeclareApplet<Carpeggio>{32, 0x0a},
    DeclareApplet<ClockDivider>{6, 0x04},
    DeclareApplet<ClkToGate>{78, 0x04},
    DeclareApplet<ClockSkip>{28, 0x04},
    DeclareApplet<CVSeq>{95, 0x00},
    DeclareApplet<DivSeq>{68, 0x06},
    DeclareApplet<DivSeq10>{80, 0x06},
    DeclareApplet<DrumMap>{57, 0x02},
    DeclareApplet<EuclidO>{96, 0x00},
    DeclareApplet<EuclidX>{15, 0x02},
    DeclareApplet<EnigmaJr>{45, 0x02},
    DeclareApplet<MarkoV>{98, 0x00},
    DeclareApplet<MarkovPerc>{97, 0x00},
    DeclareApplet<MiniArp>{92, 0x00},
    DeclareApplet<Pigeons>{71, 0x02},
    DeclareApplet<TruthCat3>{94, 0x00},
    DeclareApplet<TruthCat4>{93, 0x00},
    DeclareApplet<PolyDiv>{72, 0x06},
    DeclareApplet<ProbabilityDivider>{59, 0x04},
    DeclareApplet<ProbabilityMelody>{62, 0x04},
    DeclareApplet<ResetClock>{70, 0x14},
    DeclareApplet<Seq32>{75, 0x02},
    DeclareApplet<SeqPlay7>{76, 0x02},
    DeclareApplet<SequenceX>{14, 0x02},
    DeclareApplet<ShiftReg>{77, 0x45},
    DeclareApplet<Shredder>{58, 0x01},
    DeclareApplet<Strum>{74, 0x08},
    DeclareApplet<SwitchSeq>{38, 0x10},
    DeclareApplet<TrigSeq>{11, 0x06},
    DeclareApplet<TrigSeq16>{25, 0x06},
    DeclareApplet<TwoRings>{18, 0x02},
    DeclareApplet<TB_3PO>{60, 0x02},
#endif
#ifdef APPLETS_QUANTIZERS
    DeclareApplet<Chordinator>{64, 0x08},
    DeclareApplet<Calibr8>{88, 0x10},
    DeclareApplet<DualQuant>{9, 0x08},
    DeclareApplet<DuoTET>{63, 0x08},
    DeclareApplet<OffsetQuant>{90, 0x08},
    DeclareApplet<EnsOscKey>{35, 0x08},
    DeclareApplet<MultiScale>{73, 0x08},
    DeclareApplet<ScaleDuet>{26, 0x08},
    DeclareApplet<SeQuant>{86, 0x08},
    DeclareApplet<Squanch>{46, 0x08},
#endif
#ifdef APPLETS_MODULATION
    DeclareApplet<ADSREG>{8, 0x01},
    DeclareApplet<ADEG>{34, 0x01},
    DeclareApplet<CVRecV2>{24, 0x02},
    DeclareApplet<EbbAndLfo>{7, 0x01},
    DeclareApplet<EnvSeq>{91, 0x02},
    DeclareApplet<LowerRenz>{21, 0x01},
    DeclareApplet<Relabi>{89, 0x01},
    DeclareApplet<RndWalk>{69, 0x01},
    DeclareApplet<Stairs>{61, 0x01},
    DeclareApplet<VectorEG>{52, 0x01},
    DeclareApplet<VectorLFO>{49, 0x01},
    //DeclareApplet<VectorMod>{53, 0x01}, // awkward middle child
    DeclareApplet<VectorMorph>{54, 0x01},
#endif
#ifdef APPLETS_LOGIC_UTILITY
    DeclareApplet<AttenuateOffset>{56, 0x10},
    DeclareApplet<Brancher>{4, 0x14},
    DeclareApplet<Button>{65, 0x10},
    DeclareApplet<Calculate>{12, 0x10},
    DeclareApplet<Combin8>{82, 0x10},
    DeclareApplet<Compare>{30, 0x10},
    DeclareApplet<Cumulus>{5, 0x40},
    DeclareApplet<EnvFollow>{42, 0x11},
    DeclareApplet<GateDelay>{29, 0x04},
    DeclareApplet<GatedVCA>{17, 0x50},
    DeclareApplet<Logic>{10, 0x44},
    DeclareApplet<Metronome>{50, 0x04},
    DeclareApplet<hMIDIIn>{150, 0x20},
    DeclareApplet<hMIDIOut>{27, 0x20},
    DeclareApplet<Schmitt>{40, 0x40},
    DeclareApplet<Scope>{23, 0x80},
    DeclareApplet<ShiftGate>{48, 0x45},
    DeclareApplet<Shuffle>{36, 0x04},
    DeclareApplet<Slew>{19, 0x01},
    DeclareApplet<Switch>{3, 0x10},
    DeclareApplet<TLNeuron>{13, 0x40},
    DeclareApplet<Trending>{37, 0x40},
    DeclareApplet<Tuner>{39, 0x80},
    DeclareApplet<Voltage>{43, 0x10},
    DeclareApplet<Xfader>{33, 0x10},
    DeclareApplet<Panner>{100, 0x10},
#endif
#ifdef APPLETS_WEIRDSTUFF
    DeclareApplet<BitBeat>{79, 0x01},
    DeclareApplet<BootsNCat>{55, 0x80},
    DeclareApplet<BugCrack>{51, 0x80},
    DeclareApplet<Binary>{41, 0x41},
    DeclareApplet<DrLoFi>{16, 0x80},
    DeclareApplet<Palimpsest>{20, 0x02},
    //DeclareApplet<Ponglet>{99, 0x00},
    DeclareApplet<RunglBook>{44, 0x01},
#endif
#ifdef APPLETS_CRAZYTOWN
    DeclareApplet<MidiLoop>{81, 0x20},
    DeclareApplet<GameOfLife>{22, 0x01},
    DeclareApplet<WTVCO>{67, 0x80},
#endif

#endif // !PEWPEWPEW

};


namespace HS {
  static constexpr auto & available_applets = reg.applets;
  constexpr int HEMISPHERE_AVAILABLE_APPLETS = ARRAY_SIZE(available_applets);

  uint64_t hidden_applets[2] = { 0, 0 };
  bool applet_is_hidden(const int& index) {
    return (hidden_applets[index/64] >> (index%64)) & 1;
  }
  void showhide_applet(const int& index) {
    const int seg = index/64;
    hidden_applets[seg] = hidden_applets[seg] ^ (uint64_t(1) << (index%64));
  }

  const char * get_applet_name(const int index) {
    return available_applets[index].instance[0]->applet_name();
  }
  const uint8_t * get_applet_icon(const int index) {
    return available_applets[index].instance[0]->applet_icon();
  }

  constexpr int get_applet_index_by_id(const int& id) {
    int index = 0;
    for (int i = 0; i < HEMISPHERE_AVAILABLE_APPLETS; i++)
    {
        if (available_applets[i].id == id) index = i;
    }
    return index;
  }

  int get_next_applet_index(int index, const int dir) {
    do {
      index += dir;
      if (index >= HEMISPHERE_AVAILABLE_APPLETS) index = 0;
      if (index < 0) index = HEMISPHERE_AVAILABLE_APPLETS - 1;
    } while (applet_is_hidden(index));

    return index;
  }
}
