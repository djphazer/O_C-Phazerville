// Copyright (c) 2018, Jason Justian
// Copyright (c) 2024, Nicholas J. Michalek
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

#pragma once

#ifdef USB_GAMEPAD
#include <USBHost_t36.h>
#include "HSGamepad.h"
#endif
#include "PresetEngine.h"

// per bank file
static constexpr int QUAD_PRESET_COUNT = 32;
static constexpr int AUDIO_MAGIC_OFFSET = 1024; // something bigger than PRESET_COUNT, just for runtime
static constexpr int PRESET_FILE_REVISION = 1;

using namespace HS;

OC_APP_CLASS(AppQuadrants, TWOCCS("QS"), "Quadrants", "4x Applets"),
  public HSApplication {
public:
  OC_APP_INTERFACE_DECLARE(AppQuadrants, 0);

    bool OwnsEncoderChord() const override { return view_state == AUDIO_SETUP; }
    bool PresetModified() const override { return preset_modified; }

    FLASHMEM void Start() {
        audio_app.Init();

        //bank_filename[16] = "BANK_000.DAT";
        bank_num = 0;
        preset_id = -1;
        audio_preset_id = -1;
        queued_preset = -1;
        preset_cursor = 0;

        //HemisphereApplet *active_applet[4]; // Pointers to actual applets
        view_slot[0] = 0;
        view_slot[1] = 0;
        config_cursor = LOAD_PRESET;

        select_mode = -1;
        zoom_slot = HEM_SIDE(0);
        zoom_cursor = ZOOM_PICK_APPLET;
        click_tick = 0;
        first_click = -1;

        mask = 0;
        last_mask = 0;

        Randomizer();
        //SetApplet(HEM_SIDE(0), HS::get_applet_index_by_id(18)); // DualTM
        //SetApplet(HEM_SIDE(1), HS::get_applet_index_by_id(15)); // EuclidX
        //SetApplet(HEM_SIDE(2), HS::get_applet_index_by_id(68)); // DivSeq
        //SetApplet(HEM_SIDE(3), HS::get_applet_index_by_id(71)); // Pigeons
    }

    FLASHMEM void Resume() {
        const int hint = OC::PresetEngine::ConsumeQuadrantsRecallHint();
        if (hint >= 0) {
            bank_num = (uint8_t)hint;
            scratch_bank = 0;
            preset_id = -1;
            queued_preset = -1;
            preset_cursor = 0;
        }

        SetBank(bank_num);
        // a recalled bus preset is always stored as preset A,
        // so don't follow the last-preset key that came along with it
        if (hint >= 0) queued_preset = -1;

        if (preset_id < 0) {
          LoadFromPreset((queued_preset < 0 ? 0 : queued_preset) + AUDIO_MAGIC_OFFSET*2);
          queued_preset = -1;
        }
        if (config_page == LOADSAVE_POPUP) leave_scratch_bank();


        for (auto& env : HS::env_) env.reset();
    }
    FLASHMEM void Suspend() {
        if (preset_id >= 0) {
            if (HS::auto_save_enabled) {
              return_to_scratch();
              StoreToPreset(preset_id);
            }
            // TODO
            //OnSendSysEx();
        }
    }

    FLASHMEM void SetBank(uint8_t id) {
      bank_filename[5] = '0' + char(id / 100);
      bank_filename[6] = '0' + char(id / 10 % 10);
      bank_filename[7] = '0' + char(id % 10);

      bool success = false;
      if (SDcard_Ready) // load from SD card
        success = PhzConfig::load_config(bank_filename, SD);

      if (!success) // fallback load from LFS
        PhzConfig::load_config(bank_filename);

      LoadGlobals();

      // Version flag - for future reconfigurations...
      //  - This can be used to migrate old data after breaking changes to the schema
      //  - Right now, its existence indicates v1.10.1+
      uint64_t data = 0;
      bool version_key_present = PhzConfig::getValue(VERSION_KEY, data);
      int preset_file_revision = version_key_present? data : 0;

      // Data migration to protect against a bug in v1.10
      // This can be removed later, when we're sure no one is still using broken preset files...
      if (!version_key_present) {
        for (size_t i = 0; i < QUAD_PRESET_COUNT; ++i) {
          PhzConfig::deleteKey((i << 11) | (CVMAP_KEY + 1));
          PhzConfig::deleteKey((i << 11) | (TRIGMAP_KEY + 1));
        }
      }
      if (preset_file_revision < 1) {
        // migrations from v1.x to v2.0 go here
        // these are handled elsewhere in Unpack() functions:
        // - CVInputMap sources got remapped
        // - MIDI Map functions got remapped
      }

      // update version key after all data migrations
      PhzConfig::setValue(VERSION_KEY, PRESET_FILE_REVISION);
    }

    // lower 11 bits of PhzConfig KEY
    // Audio applet data keys also use 11 bits, with the upper 3 being non-zero...
    // - watch out for collisions, especially on Preset A (index 0)
    enum PresetDataKeys : uint16_t {
        APPLET_METADATA_KEY = 0, // applet ids
        CLOCK_DATA_KEY = 1,
        GLOBALS_KEY = 2,
        ANCIENT_TRIGMAP_KEY = 3, // from v1.9
        ANCIENT_CVMAP_KEY = 4, // from v1.9
        OUTSKIP_KEY = 5,
        OUTSLEW_KEY = 6,
        OUTATTEN_KEY = 7,
        INSKIP_KEY = 8,

        APPLET_L1_DATA_KEY = 10,
        APPLET_R1_DATA_KEY = 11,
        APPLET_L2_DATA_KEY = 12,
        APPLET_R2_DATA_KEY = 13,

        CVMAP_KEY = 20, // 16-bit CVInputMap, multiple pages

        OLD_TRIGMAP_KEY = 30, // 2 blobs, 16-bit DigitalInputMap
        TRIGMAP_KEY = 32, // 32-bit DigitalInputMap, 4 pages

        // 100s = Globals
        FILTERMASK1_KEY = 100,
        FILTERMASK2_KEY = 101,
        LAST_PRESET_KEY = 102,

        MIDI_GLOBALS_KEY  = 110,
        PRESET_JUMP_KEY = 111,

        MIDI_MAPS_KEY   = 150, // + 0..32

        // 200s = Quantizers
        Q_ENGINE_KEY    = 200, // + slot number (200 - 207)

        // 256 = used by Audio Applets

        // 300-428 = Sequences (aka Patterns)
        SEQUENCES_KEY   = 300, // + blob index

        // More ranges used by Audio Applet data:
        // 512-522
        // 768-778
        // 1024+
        // ... check AudioAppletSubapp to be sure!

        GAMEPAD_MAPS_KEY = 600,

        VERSION_KEY = 0xFFFF // 65535
    };

    FLASHMEM void DeletePreset(int id) {
        uint16_t preset_key = id << 11;
        // non-global values are all 0-99 in the enum
        for (int i = 0; i < 100; ++i) {
          PhzConfig::deleteKey(preset_key | i);
        }
        // TODO:
        //audio_app.deletePresetData(id);
    }

    void StoreToPreset(int id);
    FLASHMEM void store_to_preset(int id) {
      preset_id = id;
      audio_preset_id = id;
      scratch_bank = 0;
      // preset id is upper 5 bits - 32 presets per bank
      const uint16_t preset_key = id << 11;

      ForEachPresetValue(preset_key, [](uint16_t key, uint64_t value) {
        PhzConfig::setValue(key, value);
      });
      PhzConfig::deleteKey(preset_key | OLD_TRIGMAP_KEY);
      PhzConfig::deleteKey(preset_key | (OLD_TRIGMAP_KEY + 1));

      audio_app.SavePreset(id);

      bool success = false;
      if (SDcard_Ready)
        success = PhzConfig::save_config(bank_filename, SD);
      else
        success = PhzConfig::save_config(bank_filename);

      if (success) {
        note_preset_synced();
        PokePopup(HS::MESSAGE_POPUP, "PRESET SAVED!");
        OC::PresetEngine::SyncPresetToSlot(bank_num, (uint8_t)id);
      }
    }

    void LoadFromPreset(int id);
    FLASHMEM void load_from_preset(int id) {
        preset_id = id;
        queued_preset = -1;
        scratch_bank = 0;
        note_preset_synced();

        uint16_t preset_key = id << 11;
        uint64_t data;

        // applet ids + misc
        if (!PhzConfig::getValue(preset_key | APPLET_METADATA_KEY, data)) return;
        if (!data) return;

        for (size_t h = 0; h < APPLET_SLOTS; h++)
        {
            int index = HS::get_applet_index_by_id( Unpack(data, PackLocation{h*8, 8}) );

            // applet data
            PhzConfig::getValue(preset_key | (APPLET_L1_DATA_KEY + h), applet_data[h]);
            SetApplet(HEM_SIDE(h), index);
            HS::get_applet(index, HEM_SIDE(h))->OnDataReceive(applet_data[h]);
        }

        // clock data
        if (!PhzConfig::getValue(preset_key | CLOCK_DATA_KEY, clock_data)) return;
        ClockSetup_instance.OnDataReceive(clock_data);
        // if the first key exists, we are assuming the rest are present...

        // vague globals
        PhzConfig::getValue(preset_key | GLOBALS_KEY, global_data);
        ClockSetup_instance.SetGlobals(global_data);

        // Input Mappings
        if (PhzConfig::getValue(preset_key | TRIGMAP_KEY, data)) {
          for (size_t i = 0; i < ADC_CHANNEL_COUNT/2; ++i) {
            UnpackPackables(data, HS::trigmap[i*2], HS::trigmap[i*2+1]);
            if (!PhzConfig::getValue(preset_key | (TRIGMAP_KEY + i+1), data)) break;
          }
        } else if (PhzConfig::getValue(preset_key | OLD_TRIGMAP_KEY, data)) {
          // migrate from v1.x
          uint16_t mapdata[4];
          UnpackPackables(data, mapdata[0], mapdata[1], mapdata[2], mapdata[3]);
          HS::trigmap[0].Unpack(mapdata[0]);
          HS::trigmap[1].Unpack(mapdata[1]);
          HS::trigmap[2].Unpack(mapdata[2]);
          HS::trigmap[3].Unpack(mapdata[3]);
          PhzConfig::getValue(preset_key | (OLD_TRIGMAP_KEY + 1), data);
          UnpackPackables(data, mapdata[0], mapdata[1], mapdata[2], mapdata[3]);
          HS::trigmap[4].Unpack(mapdata[0]);
          HS::trigmap[5].Unpack(mapdata[1]);
          HS::trigmap[6].Unpack(mapdata[2]);
          HS::trigmap[7].Unpack(mapdata[3]);
        }

        if (PhzConfig::getValue(preset_key | CVMAP_KEY, data)) {
          for (size_t i = 0; i < ADC_CHANNEL_COUNT/4; ++i) {
            UnpackPackables(data, HS::cvmap[i*4], HS::cvmap[i*4+1], HS::cvmap[i*4+2], HS::cvmap[i*4+3]);
            if (!PhzConfig::getValue(preset_key | (CVMAP_KEY + i+1), data)) break;
          }
        }

        data = 0;
        PhzConfig::getValue(preset_key | INSKIP_KEY, data);
        for (size_t i = 0; i < 8; ++i) {
          HS::frame.clockinskip[i] = Unpack(data, PackLocation{i*8, 8});
        }

        PhzConfig::getValue(preset_key | OUTSKIP_KEY, data);
        for (size_t i = 0; i < 8; ++i)
        {
          HS::frame.clockoutskip[i] = Unpack(data, PackLocation{i*8, 8});
        }

        PhzConfig::getValue(preset_key | OUTSLEW_KEY, data);
        for (size_t i = 0; i < 8; ++i)
        {
          HS::frame.output_slew[i] = Unpack(data, PackLocation{i*8, 8});
        }

        const bool has_output_atten = PhzConfig::getValue(preset_key | OUTATTEN_KEY, data);
        for (size_t i = 0; i < 8; ++i)
        {
          HS::frame.output_atten[i] = has_output_atten ? Unpack(data, PackLocation{i*8, 8}) : 60;
        }

        //LoadGlobals();

        PokePopup(PRESET_POPUP, OC::Strings::capital_letters[id]);
    }
    FLASHMEM void load_audio(int id) {
        audio_preset_id = id;
        audio_app.LoadPreset(id);
        PokePopup(PRESET_POPUP, OC::Strings::capital_letters[id]);
    }
    FLASHMEM void LoadGlobals() {
        // applet filtering
        PhzConfig::getValue(FILTERMASK1_KEY, HS::hidden_applets[0]);
        PhzConfig::getValue(FILTERMASK2_KEY, HS::hidden_applets[1]);
        uint64_t data = 0;
        if (PhzConfig::getValue(LAST_PRESET_KEY, data)) {
          queued_preset = constrain(int(data), 0, QUAD_PRESET_COUNT - 1);
        }

        if (PhzConfig::getValue(MIDI_GLOBALS_KEY, data)) {
          UnpackPackables(data,
              HS::frame.MIDIState.pc_channel,
              HS::frame.MIDIState.bend_range,
              midi_thru_disable,
              midi_clkrx_disable,
              midi_clktx_disable,
              midi_msgrx_disable,
              midi_msgtx_disable
          );
        }
        if (midi_thru_disable & mMaskSerial) MIDI1.turnThruOff();
        else MIDI1.turnThruOn();

        if (PhzConfig::getValue(PRESET_JUMP_KEY, data))
          UnpackPackables(data, jump_trig_);

        // Global quantizer settings
        for (size_t qslot = 0; qslot < QUANT_CHANNEL_COUNT; ++qslot) {
          if (!PhzConfig::getValue(Q_ENGINE_KEY + qslot, data))
              break;
          auto &q = q_engine[qslot];
          UnpackPackables(data,
              q.scale,
              q.octave,
              q.root_note,
              q.mask);
          q.Reconfig();
        }

        // Global MIDI Maps
        for (size_t midx = 0; midx < MIDIMAP_MAX; ++midx) {
          if (!PhzConfig::getValue(MIDI_MAPS_KEY + midx, data))
              break;
          UnpackPackables(data, frame.MIDIState.mapping[midx]);
        }
        frame.MIDIState.UpdateMidiChannelFilter();
        frame.MIDIState.UpdateMaxPolyphony();

#ifdef USB_GAMEPAD
        // Global Gamepad Maps
        for (size_t gpx = 0; gpx < GAMEPAD_MAP_MAX / 4; ++gpx) {
          if (!PhzConfig::getValue(GAMEPAD_MAPS_KEY + gpx, data))
              break;
          UnpackPackables(data,
            frame.GamepadState.mapping[gpx * 4 + 0],
            frame.GamepadState.mapping[gpx * 4 + 1],
            frame.GamepadState.mapping[gpx * 4 + 2],
            frame.GamepadState.mapping[gpx * 4 + 3]
          );
        }
#endif
        // User Patterns aka Sequences
        for (size_t i = 0; i < OC::Patterns::PATTERN_USER_COUNT; ++i) {
          for (size_t step = 0; step < ARRAY_SIZE(OC::Pattern::notes); ++step) {
            if ((step & 0x3) == 0x0) {
              data = 0;
              if (!PhzConfig::getValue(SEQUENCES_KEY + ((i << 2) | (step >> 2)), data))
                break;
            }
            OC::user_patterns[i].notes[step] = Unpack(data, PackLocation{(step & 0x3)*16, 16});
          }
        }
    }
    void ProcessQueue() {
      if (queued_preset >= 0) {
        LoadFromPreset(queued_preset);
      }
    }
    void QueuePresetLoad(int id) {
      if (HS::clock_m.IsRunning()) {
        queued_preset = id;
        HS::clock_m.BeatSync( [this](){ ProcessQueue(); } );
      }
      else
        LoadFromPreset(id);
    }

    void ChangePreset(int dir) {
      if (dir == 0) return;
      int id = (preset_id < 0) ? 0 : preset_id;
      for (int i = 0; i < QUAD_PRESET_COUNT; i++) {
        id = (id + dir + QUAD_PRESET_COUNT) % QUAD_PRESET_COUNT;
        if (isValidPreset(id)) {
          QueuePresetLoad(id);
          return;
        }
      }
    }
    void JumpToNextPreset() {
      ChangePreset(1);
    }

    void SetAudioSetup(bool on) {
      view_state = on ? AUDIO_SETUP : APPLETS;
    }

    // does not modify the preset, only the current state
    void SetApplet(HEM_SIDE hemisphere, int index) {
        /*noInterrupts();*/
        HemisphereApplet* next_ = HS::get_applet(index, hemisphere);
        HemisphereApplet* old_ = active_applet[hemisphere];
        if (next_ == old_) {
            next_applet_index[hemisphere] = active_applet_index[hemisphere] = index;
            return;
        }
        next_->BaseStart(hemisphere);
        // make sure we've called Start before changing the shared pointer
        active_applet[hemisphere] = next_;
        // unload previous applet after swapping
        if (old_) old_->Unload();
        next_applet_index[hemisphere] = active_applet_index[hemisphere] = index;
        /*interrupts();*/
    }
    void ChangeApplet(HEM_SIDE h, int dir) {
        int index = HS::get_next_applet_index(next_applet_index[h], dir);
        next_applet_index[h] = index;
    }

    FLASHMEM void HandleMIDIMessage(const HS::MIDIMessage &msg) final {
      for (int h = 0; h < APPLET_SLOTS; h++) {
        active_applet[h]->OnMIDIMessage(msg);
      }
      audio_app.OnMIDIMessage(msg);
    }

    void Controller() {
        HS::MIDIMessage int_msg;
        while (HS::frame.MIDIState.PopInternalMsg(int_msg)) {
          for (int h = 0; h < APPLET_SLOTS; h++) {
            active_applet[h]->OnMIDIMessage(int_msg);
          }
          audio_app.OnMIDIMessage(int_msg);
        }

        // this might be triggered by the internal clock...
        if (jump_trig_.Clock() && !HS::clock_m.auto_reset) {
          JumpToNextPreset();
          // ^ this will sometimes queue a preset load

          // The paradox is we need to process the clock first, in case jump_trig needs it,
          // but then jump_trig will queue another preset load,
          // so we have to process the queue again.
          if (jump_trig_.is_clock()) ProcessQueue();
        }

        // execute Applets
        for (int h = 0; h < APPLET_SLOTS; h++)
        {
            if (HS::clock_m.auto_reset)
                active_applet[h]->Reset();

            active_applet[h]->Controller();
        }
        audio_app.Controller();
        HemisphereApplet::ProcessCursors();
    }

    FLASHMEM void DrawFullScreen() const {
      // applet UI view, fullscreen and parked
      active_applet[zoom_slot]->BaseView(true, true);
      // Applets 3 and 4 get inverted titles
      if (zoom_slot > 1) gfxInvert(0 + (zoom_slot%2)*64, 0, 63, 10);
      // a helpful arrow
      gfxIcon(64 - 8*(zoom_slot & 1), 1, DOWN_ICON, true);
    }
    FLASHMEM void DrawAppletConfig() const {
      if (select_mode == zoom_slot) {
        showhide_cursor.Scroll(next_applet_index[zoom_slot] - showhide_cursor.cursor_pos());
        DrawAppletList(CursorBlink());
        // dotted screen border during applet select
        gfxFrame(0, 0, 128, 64, true);
        return;
      }

      // applet UI view, fullscreen, not parked
      active_applet[zoom_slot]->BaseView(true, false);
      // Applets 3 and 4 get inverted titles
      if (zoom_slot > 1) gfxInvert(0 + (zoom_slot%2)*64, 0, 63, 10);

      const char* const zoomactions[] = {"Reset","Copy","Paste"};
      const bool rightside = (zoom_slot & 1);
      // draw cursors for editing applet select and input maps
      switch (zoom_cursor) {
        case ZOOM_PICK_APPLET:
          if (CursorBlink())
            gfxIcon(64 - 8*rightside, 1, rightside? RIGHT_ICON : LEFT_ICON, true);
          break;
        case ZOOM_RESET:
        case ZOOM_COPY:
        case ZOOM_PASTE:
          gfxPrint(71 - 45*rightside, 1, zoomactions[zoom_cursor]);
          if (CursorBlink())
            gfxIcon(64 - 8*rightside, 1, rightside? LEFT_ICON : RIGHT_ICON, true);
          break;
        default:
          if (isEditing) {
            const int x = 64*((zoom_cursor-ZOOM_TRIG1)%2);
            const int y = 13 + 10*((zoom_cursor-ZOOM_TRIG1)/2);
            gfxInvert(x, y, 19, 9);
            gfxFrame(x, y, 19, 9, true);

            if (zoom_cursor <= ZOOM_TRIG2) {
              // trigmap & clock multiplier
              const int io_chan = zoom_slot * 2 + zoom_cursor - ZOOM_TRIG1;
              const int mult = HS::clock_m.GetMultiply(io_chan);

              graphics.clearRect(x, y - 9, 36, 8);
              graphics.drawBitmap8(x, y - 9, 8, RIGHT_ICON);
              graphics.drawBitmap8(x + 8, y - 9, 8, CLOCK_ICON);
              graphics.setPrintPos(x + 16, y - 9);
              graphics.print((mult >= 0) ? "x" : "/");
              graphics.print((mult >= 0) ? mult : 1 - mult);
            }
            if (zoom_cursor >= ZOOM_OUT1) {
              gfxIcon(x + 18, y + 1, DOWN_ICON, true);

              graphics.clearRect(0, y + 10, 127, 20);
              gfxPrint(x, y+10, "Slew=");
              gfxPrint(HS::frame.output_slew[zoom_slot*2 + zoom_cursor-ZOOM_OUT1]);
              gfxPrint("%");

              const int att = Atten(HS::frame.output_atten[zoom_slot*2 + zoom_cursor-ZOOM_OUT1]);
              gfxPrint(x, y+20, "Lvl=");
              if (att < 0) gfxPrint("-");
              graphics.printf("%d.%d%%", abs(att) / 10, abs(att) % 10);
            }
          } else {
            if (CursorBlink()) {
              const int x = 18 + 64*((zoom_cursor-ZOOM_TRIG1)%2);
              const int y = 14 + 10*((zoom_cursor-ZOOM_TRIG1)/2);
              gfxIcon(x, y, LEFT_ICON, true);
            }
          }
          break;
      }

      gfxDisplayInputMapEditor();
    }

    FLASHMEM void DrawOverview() const {
      active_applet[0]->gfxHeader(0);
      active_applet[1]->gfxHeader(0);
      active_applet[2]->gfxHeader(54);
      active_applet[3]->gfxHeader(54);

      gfxDottedLine(63, 0, 63, 63); // vert
      gfxDottedLine(0, 32, 127, 32); // horiz

      ForAllChannels(applet) {
        ForEachChannel(ch) {
            int length;
            int max_length = 62;
            int in_bar_y = 13 + (applet>>1)*22 + (ch * 10);
            int out_bar_y = 17 + (applet>>1)*22 + (ch * 10);

            // positive values extend bars from left side of screen to the right
            // negative values go from right side to left
            length = ProportionCV(abs(DetentedIn(applet*2 + ch)), max_length);
            if (DetentedIn(applet*2 + ch) < 0)
                active_applet[applet]->gfxFrame(max_length - length, in_bar_y, length, 3);
            else
                active_applet[applet]->gfxFrame(0, in_bar_y, length, 3);

            length = ProportionCV(abs(ViewOut(applet*2 + ch)), max_length);
            if (ViewOut(applet*2 + ch) < 0)
                active_applet[applet]->gfxRect(max_length - length, out_bar_y, length, 3);
            else
                active_applet[applet]->gfxRect(0, out_bar_y, length, 3);
        }
      }
    }

    // vertical separator, solid while the preset has unsaved changes
    void DrawSeparator() const {
      if (preset_modified) graphics.drawVLine(63, 0, 64);
      else graphics.drawLine(63, 0, 63, 63, 2);
    }

    // Fullscreen of all 4 CV applets
    FLASHMEM void RenderQuadApplets() const {
      graphics.setScreen(0);
      active_applet[0]->BaseView(true, true);

      graphics.setScreen(1);
      active_applet[1]->BaseView(true, true);

      // Applets 3 and 4 get inverted titles
      graphics.setScreen(2);
      active_applet[2]->BaseView(true, true);
      gfxInvert(0, 0, 63, 10);

      graphics.setScreen(3);
      active_applet[3]->BaseView(true, true);
      gfxInvert(64, 0, 63, 10); // inverted titles
    }
    // Compact default views
    FLASHMEM void RenderAll() const {
      // Screen 0 - two visible applets
      graphics.setScreen(0);
      for (int h = 0; h < 2; h++) {
        HEM_SIDE slot = HEM_SIDE(h + view_slot[h]*2);
        active_applet[slot]->BaseView();
        // Applets 3 and 4 get inverted titles
        if (slot > 1) gfxInvert(0 + h*64, 0, 63, 10);
      }
      DrawSeparator();

      // Screen 1 - Overview
      graphics.setScreen(1);
      DrawOverview();

      // Screen 2 - MISC: Fullscreen, or Config menus
      graphics.setScreen(2);
      if (preset_cursor) {
        DrawPresetSelector();
      } else if (config_page > LOADSAVE_POPUP) {
        DrawConfig();
      } else if (view_state == APPLET_FULLSCREEN) {
        DrawFullScreen();
      } else if (view_state == APPLET_CONFIG) {
        DrawAppletConfig();
      } else
        DrawConfig();

      // Screen 3 - Audio view
      // XXX: I kinda want this to fill 2 screens
      graphics.setScreen(3);
      audio_app.View();
    }

    // Config menus, or Preset picker or Overview
    FLASHMEM void DrawConfig() const {
      switch (config_page) {
        case LOADSAVE_POPUP:
          PokePopup(MENU_POPUP);
          break;

        case CONFIG_SETTINGS:
          DrawConfigMenu();
          break;

        case INPUT_SETTINGS:
          DrawInputMappings();
          break;

        case QUANTIZER_SETTINGS:
          DrawQuantizerConfig();
          break;

        default:
        case MIDI_MAPS_PAGE:
          DrawMidiMaps(config_cursor - MIDIMAP1);
          break;

        case MIDI_ROUTING_PAGE:
          DrawMidiRouting(config_cursor - MIDI_THRU_SERIAL);
          break;

        case SHOWHIDE_APPLETS:
          DrawAppletList();
          break;
      }
    }

    FLASHMEM void View() const {
        int screen = 0;
        if (preset_cursor || config_page > LOADSAVE_POPUP) {
          screen = 2;
          RenderAll();
        } else if (APPLET_FULLSCREEN == view_state) {
          RenderQuadApplets();
          screen = zoom_slot;
        } else {
          RenderAll();
          switch (view_state) {
            case AUDIO_SETUP:
              screen = 3;
              break;
            case APPLET_CONFIG:
              screen = 2;
              break;
            case OVERVIEW:
              screen = 1;
              break;
            default:
              screen = 0;
              break;
          }
        }
        display::frame_buffer.set_screen_view(screen);
        graphics.setScreen(screen);

        if (HS::q_edit)
          PokePopup(QUANTIZER_POPUP);
        else if (HS::midi_edit)
          PokePopup(MIDI_POPUP);

        // --- Popups & Overlays
        // draws on whatever screen we ended up on

        // Clock setup is an overlay
        if (clock_overlay) {
          ClockSetup_instance.View();
        } else {
          ClockSetup_instance.DrawIndicator(view_state == OVERVIEW);
        }

        // Overlay popup Load/Save menu last
        // TODO: this is kinda cool but not that important or useful
        if (HS::popup_type == HS::MENU_POPUP &&
            HS::popup_now() - HS::popup_tick < HS::popup_duration) {
          HS::DrawMenuPopup(config_cursor);
        }
    }

    void AppletRestart(HEM_SIDE slot) {
      ForEachChannel(ch) {
        const int chan = ch + slot * 2;
        clock_m.SetMultiply(0, chan);
        HS::trigmap[chan].SetGateInput(chan % 4);
        HS::trigmap[chan].Reset(true);
        HS::cvmap[chan].SetInput(chan);
        HS::cvmap[chan].SetAtten(60);
        HS::frame.output_slew[chan] = 0;
        HS::frame.output_atten[chan] = 60;
        HS::frame.clockoutskip[chan] = 0;
        HS::frame.clockinskip[chan] = 0;
      }
      active_applet[slot]->Restart();
      HS::PokePopup(HS::MESSAGE_POPUP, "Applet Reset!");
    }
    void AppletCopy(HEM_SIDE slot) {
      copy_src = slot;
      HS::PokePopup(HS::MESSAGE_POPUP, "Applet Copied!");
    }
    void AppletPaste(int slot) {
      if (slot == copy_src || copy_src < 0 || copy_src > RIGHT2_HEMISPHERE) return;
      SetApplet(HEM_SIDE(slot), active_applet_index[copy_src]);
      active_applet[slot]->OnDataReceive(active_applet[copy_src]->OnDataRequest());
      ForEachChannel(ch) {
        const int dest = ch + slot * 2;
        const int src = ch + copy_src * 2;
        HS::frame.output_slew[dest] = HS::frame.output_slew[src];
        HS::frame.output_atten[dest] = HS::frame.output_atten[src];
        HS::frame.clockoutskip[dest] = HS::frame.clockoutskip[src];
        HS::frame.clockinskip[dest] = HS::frame.clockinskip[src];
      }
      // TODO: input mappings? clock settings?
      HS::PokePopup(HS::MESSAGE_POPUP, "Applet Pasted!");
    }

    // always act-on-press for encoder
    FLASHMEM void DelegateEncoderPush(const UI::Event &event) {
        int h = (event.control == OC::CONTROL_BUTTON_L) ? LEFT_HEMISPHERE : RIGHT_HEMISPHERE;
        HEM_SIDE slot = HEM_SIDE(view_slot[h]*2 + h);

        if (config_page > HIDE_CONFIG || preset_cursor) {
          ConfigButtonPush(h);
          return;
        }
        if (view_state == AUDIO_SETUP) {
          // audio_app.HandleButtonEvent(event);
          return;
        }
        if (view_state == APPLET_FULLSCREEN) {
          active_applet[zoom_slot]->OnButtonPress();
          return;
        }
        if (view_state == APPLET_CONFIG) {
          switch (zoom_cursor) {
            case ZOOM_RESET:
              AppletRestart(zoom_slot);
              ExitFullScreen();
              break;
            case ZOOM_COPY:
              AppletCopy(zoom_slot);
              ExitFullScreen();
              break;
            case ZOOM_PASTE:
              AppletPaste(zoom_slot);
              ExitFullScreen();
              break;
            case ZOOM_PICK_APPLET:
              if (zoom_slot == select_mode) {
                SetApplet(zoom_slot, next_applet_index[zoom_slot]);
                ExitFullScreen();
              } else
                select_mode = zoom_slot;
              break;
            //// 0=select; 1,2=trigmap; 3,4=cvmap; 5,6=outmode
            case ZOOM_CV1:
            case ZOOM_CV2:
              if (CheckEditInputMapPress(
                    zoom_cursor,
                    IndexedInput(ZOOM_CV1, cvmap[zoom_slot*2]),
                    IndexedInput(ZOOM_CV2, cvmap[zoom_slot*2+1])
                  ))
                break;
            case ZOOM_TRIG1:
            case ZOOM_TRIG2:
              if (h == RIGHT_HEMISPHERE && CheckEditInputMapPress(
                    zoom_cursor,
                    IndexedInput(ZOOM_TRIG1, trigmap[zoom_slot*2]),
                    IndexedInput(ZOOM_TRIG2, trigmap[zoom_slot*2+1])
                  ))
                break;
            case ZOOM_OUT1:
            case ZOOM_OUT2:
            default:
              isEditing = !isEditing;
              break;
          }
          return;
        }

        if (view_state == OVERVIEW) {
          // TODO:
          return;
        }

        active_applet[slot]->OnButtonPress();
    }

    const HEM_SIDE ButtonToSlot(const UI::Event &event) {
      if (event.control == OC::CONTROL_BUTTON_X)
        return LEFT2_HEMISPHERE;
      if (event.control == OC::CONTROL_BUTTON_B)
        return RIGHT_HEMISPHERE;
      if (event.control == OC::CONTROL_BUTTON_Y)
        return RIGHT2_HEMISPHERE;

      //if (event.control == OC::CONTROL_BUTTON_A)
      return LEFT_HEMISPHERE; // default
    }

    // returns true if combo detected and button release should be ignored
    bool CheckButtonCombos(const UI::Event &event) {
        HEM_SIDE slot = ButtonToSlot(event);

        // hold Left Enc + (A or B) to toggle view
        if (CheckButtonCombo(OC::CONTROL_BUTTON_L | OC::CONTROL_BUTTON_A) ||
            CheckButtonCombo(OC::CONTROL_BUTTON_L | OC::CONTROL_BUTTON_B)) {
            SwapViewSlot(slot);
            return true;
        }

        // dual press A+B for Clock Setup
        if (CheckButtonCombo(OC::CONTROL_BUTTON_A | OC::CONTROL_BUTTON_B)) {
            clock_overlay = true;
            return true;
        }
        // dual press X+Y for Audio Setup
        if (CheckButtonCombo(OC::CONTROL_BUTTON_X | OC::CONTROL_BUTTON_Y)) {
            view_state = AUDIO_SETUP;
            return true;
        }
        // dual press A+X for Load Preset
        if (CheckButtonCombo(OC::CONTROL_BUTTON_A | OC::CONTROL_BUTTON_X)) {
            ShowPresetSelector();
            return true;
        }

        // dual press B+Y for Input Mapping
        if (CheckButtonCombo(OC::CONTROL_BUTTON_B | OC::CONTROL_BUTTON_Y)) {
            config_page = INPUT_SETTINGS;
            config_cursor = TRIGMAP1;
            return true;
        }

        // cancel clock view
        if (clock_overlay) {
          clock_overlay = false;
          return true;
        }

        // cancel preset select or config screens
        if (config_page || preset_cursor) {
          preset_cursor = 0;
          config_page = HIDE_CONFIG;
          HS::popup_tick = 0;
          return true;
        }

        return false;
    }

    FLASHMEM void DelegateEncoderMovement(const UI::Event &event) {
        const int increment = event.value;
        int h = (event.control == OC::CONTROL_ENCODER_L) ? LEFT_HEMISPHERE : RIGHT_HEMISPHERE;
        HEM_SIDE slot = HEM_SIDE(view_slot[h]*2 + h);
        if (HS::q_edit) {
          HS::QEditEncoderMove(h, increment);
          return;
        }
        if (HS::midi_edit) {
          HS::MEditEncoderMove(h, increment);
          return;
        }

        if (clock_overlay) {
          if (h == LEFT_HEMISPHERE)
            ClockSetup_instance.OnLeftEncoderMove(increment);
          else
            ClockSetup_instance.OnEncoderMove(increment);
          return;
        }

        if (config_page > HIDE_CONFIG || preset_cursor) {
            ConfigEncoderAction(h, increment);
            return;
        }
        if (view_state == AUDIO_SETUP) {
          audio_app.HandleEncoderEvent(event);
          return;
        }

        if (view_state == OVERVIEW) {
          // TODO:
          return;
        }

        if (view_state == APPLET_FULLSCREEN) {
          active_applet[zoom_slot]->OnEncoderMove(increment);
        } else if (view_state == APPLET_CONFIG) {
            if (select_mode == zoom_slot)
              ChangeApplet(zoom_slot, increment);
            else if (isEditing) { // enc changes value
              switch (zoom_cursor)
              {
                case ZOOM_TRIG1:
                case ZOOM_TRIG2:
                {
                  const int chan = zoom_slot*2 + zoom_cursor - ZOOM_TRIG1;
                  if (h == LEFT_HEMISPHERE) {
                    clock_m.SetMultiply(clock_m.GetMultiply(chan) + increment, chan);
                  } else if (!EditSelectedInputMap(increment))
                    HS::trigmap[chan].ChangeSource(increment);
                  break;
                }
                case ZOOM_CV1:
                case ZOOM_CV2:
                  if (!EditSelectedInputMap(increment))
                    HS::cvmap[zoom_slot*2 + zoom_cursor - ZOOM_CV1].ChangeSource(increment);
                  break;
                case ZOOM_OUT1:
                case ZOOM_OUT2:
                  if (h == LEFT_HEMISPHERE)
                    HS::frame.NudgeAtten(zoom_slot*2 + zoom_cursor - ZOOM_OUT1, increment);
                  else
                    HS::frame.NudgeSlew(zoom_slot*2 + zoom_cursor - ZOOM_OUT1, increment);
                  break;
                default:
                  isEditing = false;
                  break;
              }
            } else { // enc moves cursor
              zoom_cursor = constrain(zoom_cursor + increment, 0, ZOOM_COUNT - 1);
              ResetCursor();
            }
        } else if (event.mask & (OC::CONTROL_BUTTON_X | OC::CONTROL_BUTTON_Y)) {
            // hold down X or Y to change applet with encoder
            ChangeApplet(slot, increment);
            SetApplet(slot, next_applet_index[slot]);
            OC::ui.SetButtonIgnoreMask(event.mask);
        } else {
            active_applet[slot]->OnEncoderMove(increment);
        }
    }

    void SetConfigPageFromCursor() {
      if (config_cursor <= RANDOMIZE_PRESET) config_page = LOADSAVE_POPUP;
      else if (config_cursor < TRIGMAP1) config_page = CONFIG_SETTINGS;
      else if (config_cursor < QUANT1) config_page = INPUT_SETTINGS;
      else if (config_cursor < MIDIMAP1) config_page = QUANTIZER_SETTINGS;
      else if (config_cursor < MIDI_THRU_SERIAL) config_page = MIDI_MAPS_PAGE;
      else if (config_cursor < SHOWHIDELIST) config_page = MIDI_ROUTING_PAGE;
      else config_page = LAST_PAGE;
    }
    void ToggleConfigMenu() {
      if (config_page) {
        config_page = HIDE_CONFIG;
      } else {
        SetConfigPageFromCursor();
        if (config_page == LOADSAVE_POPUP && bank_num != 0) {
          leave_scratch_bank();
          if (bank_num != 0) {
            bank_num = 0;
            SetBank(0);
          }
        }
      }
    }
    void ShowPresetSelector() {
      leave_scratch_bank();
      config_cursor = LOAD_PRESET;
      preset_cursor = (view_state == AUDIO_SETUP ? audio_preset_id : preset_id) + 1;
    }
    // A preset bus recall loads into a scratch bank (100+). Browsing away
    // switches to bank 0, but autosaves still belong to the scratch bank.
    void leave_scratch_bank() {
      if (bank_num < 100) return;
      scratch_bank = bank_num;
      bank_num = 0;
      SetBank(0);
    }
    void return_to_scratch() {
      if (!scratch_bank) return;
      bank_num = scratch_bank;
      scratch_bank = 0;
      SetBank(bank_num);
    }

    // this toggles the view on a given side
    void SwapViewSlot(int h) {
      // h should be 0 or 1 (left or right)
      //h %= 2;

      view_slot[h] = 1 - view_slot[h];

      // also switch fullscreen to corresponding side/slot
      zoom_slot = HEM_SIDE(view_slot[h]*2 + h);
    }

    bool SlotIsVisible(HEM_SIDE h) {
      if (view_state == APPLET_FULLSCREEN)
        return zoom_slot == h;

      return (view_slot[h % 2] == h / 2);
    }
    // this brings a specific applet into view on the appropriate side
    void SwitchToSlot(HEM_SIDE h) {
      view_slot[h % 2] = h / 2;
      zoom_slot = h;
    }

    void ExitFullScreen() {
      view_state = APPLETS;
      isEditing = false;
      ClearEditInputMap();
      select_mode = -1;
    }
    void SetFullScreen(HEM_SIDE hemisphere) {
      SwitchToSlot(hemisphere);
      view_state = APPLET_FULLSCREEN;
      isEditing = false;
      ClearEditInputMap();
      select_mode = -1;
    }
    void SetAppletConfig(HEM_SIDE hemisphere) {
      SwitchToSlot(hemisphere);
      view_state = APPLET_CONFIG;
      isEditing = false;
      ClearEditInputMap();
      select_mode = -1;
    }

protected:
    bool CheckButtonCombo(uint16_t combo) {
        return mask == combo && mask != last_mask;
    }

private:
    char bank_filename[16] = "BANK_000.DAT";
    uint8_t bank_num = 0;
    uint8_t scratch_bank = 0;
    int queued_preset = -1;
    int preset_cursor = 0;
    int copy_src = -1;
    HemisphereApplet *active_applet[4]; // Pointers to actual applets
    int active_applet_index[4]; // Indexes to applets
                      // Left side: 0,2
                      // Right side: 1,3
    int next_applet_index[4]; // queued from UI thread, handled by Controller
    uint64_t clock_data, global_data, applet_data[4]; // cache of applet data

    // unsaved-changes marker: compare a hash of the preset values to the
    // hash taken right after the last load/save
    static constexpr uint32_t kFpSettleMs = 300;
    static constexpr uint32_t kFpCheckMs = 250;
    uint32_t fp_baseline = 0;
    bool fp_valid = false;
    bool preset_modified = false;
    uint32_t fp_rebase_at = 1;
    uint32_t fp_last_check = 0;
    uint32_t fp_seen_ops = 0;

    void note_preset_synced() {
      fp_rebase_at = millis() + kFpSettleMs;
      if (!fp_rebase_at) fp_rebase_at = 1;
      preset_modified = false;
    }
    void track_modified();
    uint32_t state_fingerprint();

    template <typename Put>
    void ForEachPresetValue(uint16_t preset_key, Put &&put) {
      // clock data
      put(preset_key | CLOCK_DATA_KEY, ClockSetup_instance.OnDataRequest());

      // vague globals
      put(preset_key | GLOBALS_KEY, ClockSetup_instance.GetGlobals());

      uint64_t data = 0;
      // Input Mappings
      for (size_t i = 0; i < ADC_CHANNEL_COUNT/4; ++i) {
        put(preset_key | (TRIGMAP_KEY + i*2), PackPackables(HS::trigmap[i*4], HS::trigmap[i*4+1]));
        put(preset_key | (TRIGMAP_KEY + i*2 + 1), PackPackables(HS::trigmap[i*4+2], HS::trigmap[i*4+3]));
        put(preset_key | (CVMAP_KEY + i),
            PackPackables(HS::cvmap[i*4], HS::cvmap[i*4+1], HS::cvmap[i*4+2], HS::cvmap[i*4+3]));
      }

      data = 0;
      for (size_t i = 0; i < 8; ++i) Pack(data, PackLocation{i*8, 8}, HS::frame.clockinskip[i]);
      put(preset_key | INSKIP_KEY, data);
      data = 0;
      for (size_t i = 0; i < 8; ++i) Pack(data, PackLocation{i*8, 8}, HS::frame.clockoutskip[i]);
      put(preset_key | OUTSKIP_KEY, data);
      data = 0;
      for (size_t i = 0; i < 8; ++i) Pack(data, PackLocation{i*8, 8}, HS::frame.output_slew[i]);
      put(preset_key | OUTSLEW_KEY, data);
      data = 0;
      for (size_t i = 0; i < 8; ++i)
        Pack(data, PackLocation{i*8, 8}, static_cast<uint8_t>(HS::frame.output_atten[i]));
      put(preset_key | OUTATTEN_KEY, data);

      data = 0;
      for (size_t h = 0; h < APPLET_SLOTS; h++) {
        const int index = active_applet_index[h];
        Pack(data, PackLocation{h*8,8}, HS::appletIds[index]);

        // applet data
        put(preset_key | (APPLET_L1_DATA_KEY + h),
            HS::get_applet(index, HEM_SIDE(h))->OnDataRequest());
      }
      // applet ids, and maybe some other stuff?
      put(preset_key | APPLET_METADATA_KEY, data);

      // applet filtering is actually just global
      put(FILTERMASK1_KEY, HS::hidden_applets[0]);
      put(FILTERMASK2_KEY, HS::hidden_applets[1]);
      put(LAST_PRESET_KEY, HS::preset_id);

      put(MIDI_GLOBALS_KEY, PackPackables(
        HS::frame.MIDIState.pc_channel,
        HS::frame.MIDIState.bend_range,
        midi_thru_disable,
        midi_clkrx_disable,
        midi_clktx_disable,
        midi_msgrx_disable,
        midi_msgtx_disable
      ));
      put(PRESET_JUMP_KEY, PackPackables(jump_trig_));

      // Global quantizer settings
      for (size_t qslot = 0; qslot < QUANT_CHANNEL_COUNT; ++qslot) {
        /*
          // XXX: fine-tuning stuff from Calibr8or that should also be global
          int8_t offset;
          int16_t scale_factor; // precision of 0.01% as an offset from 100%
          int8_t transpose; // in semitones
        */
        auto &q = q_engine[qslot];
        put(Q_ENGINE_KEY + qslot, PackPackables(q.scale, q.octave, q.root_note, q.mask));
      }

      // Global MIDI Maps
      for (size_t midx = 0; midx < MIDIMAP_MAX; ++midx)
        put(MIDI_MAPS_KEY + midx, PackPackables(frame.MIDIState.mapping[midx]));

#ifdef USB_GAMEPAD
      // Global Gamepad Maps
      for (size_t gpx = 0; gpx < GAMEPAD_MAP_MAX / 4; ++gpx) {
        put(GAMEPAD_MAPS_KEY + gpx, PackPackables(
          frame.GamepadState.mapping[gpx * 4 + 0],
          frame.GamepadState.mapping[gpx * 4 + 1],
          frame.GamepadState.mapping[gpx * 4 + 2],
          frame.GamepadState.mapping[gpx * 4 + 3]
        ));
      }
#endif

      // User Patterns aka Sequences
      for (size_t i = 0; i < OC::Patterns::PATTERN_USER_COUNT; ++i) {
        data = 0;
        for (size_t step = 0; step < ARRAY_SIZE(OC::Pattern::notes); ++step) {
          Pack(data, PackLocation{(step & 0x3)*16, 16}, (uint16_t)OC::user_patterns[i].notes[step]);
          if ((step & 0x3) == 0x3) {
            put(SEQUENCES_KEY + ((i << 2) | (step >> 2)), data);
            data = 0;
          }
        }
      }
    }
    bool view_slot[2] = {0, 0}; // Two applets on each side, only one visible at a time
    int config_cursor = LOAD_PRESET;

    int select_mode = -1;
    HEM_SIDE zoom_slot; // Which of the hemispheres (if any) is in fullscreen/help mode
    int zoom_cursor; // QuadZoomCursor
    uint32_t click_tick; // Measure time between clicks for double-click
    int first_click; // The first button pushed of a double-click set, to see if the same one is pressed

    // Button combos can cause multiple triggers if the buttons are pressed
    // close enough together. Each press will have its own event with both
    // button marked in the mask. So, we track mask history to ensure button
    // state has actually changed between events to register a combo.
    uint16_t mask = 0;
    uint16_t last_mask = 0;

    // State machine
    enum QuadrantsView {
      APPLETS,
      APPLET_FULLSCREEN,
      APPLET_CONFIG,
      OVERVIEW,
      //CONFIG_MENU,
      //PRESET_PICKER,
      //CLOCK_SETUP,
      AUDIO_SETUP,
    };
    QuadrantsView view_state = APPLETS;
    bool clock_overlay = false;

    enum QuadZoomCursor {
      ZOOM_RESET, ZOOM_COPY, ZOOM_PASTE,
      ZOOM_PICK_APPLET,
      ZOOM_TRIG1, ZOOM_TRIG2,
      ZOOM_CV1, ZOOM_CV2,
      ZOOM_OUT1, ZOOM_OUT2,

      ZOOM_COUNT
    };

    enum QuadrantsConfigPage {
      HIDE_CONFIG,
      LOADSAVE_POPUP,
      CONFIG_SETTINGS,
      INPUT_SETTINGS,
      QUANTIZER_SETTINGS,
      MIDI_MAPS_PAGE,
      MIDI_ROUTING_PAGE,
      SHOWHIDE_APPLETS,

      LAST_PAGE = SHOWHIDE_APPLETS
    };
    int config_page = HIDE_CONFIG;

    enum QuadrantsConfigCursor {
        DELETE_PRESET,
        LOAD_PRESET, SAVE_PRESET,
        AUTO_SAVE,
        RANDOMIZE_PRESET, // past this point goes full screen

        // General Settings
        TRIG_LENGTH,
        SCREENSAVER_MODE,
        CURSOR_MODE,
        PRESET_JUMP_TRIG,
        MIDI_BEND_RANGE,
        MIDI_PC_CHANNEL,
        AUTO_MIDI,
        MIDI_POLY_MODE,

        // Input Remapping
        TRIGMAP1, TRIGMAP2, TRIGMAP3, TRIGMAP4,
        CVMAP1, CVMAP2, CVMAP3, CVMAP4,
        TRIGMAP5, TRIGMAP6, TRIGMAP7, TRIGMAP8,
        CVMAP5, CVMAP6, CVMAP7, CVMAP8,

        // Global Quantizers: 4x(Scale, Root, Octave, Mask?)
        QUANT1, QUANT2, QUANT3, QUANT4,
        QUANT5, QUANT6, QUANT7, QUANT8,

        // MIDI Mappings
        MIDIMAP1, MIDIMAP2, MIDIMAP3, MIDIMAP4,
        MIDIMAP5, MIDIMAP6, MIDIMAP7, MIDIMAP8,
        MIDIMAP9, MIDIMAP10, MIDIMAP11, MIDIMAP12,
        MIDIMAP13, MIDIMAP14, MIDIMAP15, MIDIMAP16,
        MIDIMAP17, MIDIMAP18, MIDIMAP19, MIDIMAP20,
        MIDIMAP21, MIDIMAP22, MIDIMAP23, MIDIMAP24,
        MIDIMAP25, MIDIMAP26, MIDIMAP27, MIDIMAP28,
        MIDIMAP29, MIDIMAP30, MIDIMAP31, MIDIMAP32,

        // MIDI Routing
        MIDI_THRU_SERIAL,  MIDI_THRU_USBDEV,  MIDI_THRU_USBHOST1,  MIDI_THRU_USBHOST2,
        MIDI_CLKRX_SERIAL, MIDI_CLKRX_USBDEV, MIDI_CLKRX_USBHOST1, MIDI_CLKRX_USBHOST2,
        MIDI_CLKTX_SERIAL, MIDI_CLKTX_USBDEV, MIDI_CLKTX_USBHOST1, MIDI_CLKTX_USBHOST2,
        MIDI_MSGRX_SERIAL, MIDI_MSGRX_USBDEV, MIDI_MSGRX_USBHOST1, MIDI_MSGRX_USBHOST2,
        MIDI_MSGTX_SERIAL, MIDI_MSGTX_USBDEV, MIDI_MSGTX_USBHOST1, MIDI_MSGTX_USBHOST2,
        // room for the Bus column (5x5 grid on Buchla hardware)
        MIDI_ROUTING_BUS1, MIDI_ROUTING_BUS2, MIDI_ROUTING_BUS3,
        MIDI_ROUTING_BUS4, MIDI_ROUTING_BUS5,

        // Applet visibility (dummy position)
        SHOWHIDELIST,

        MAX_CURSOR = MIDI_ROUTING_BUS5
    };
    int MaxCursor() const {
      return MIDI_THRU_SERIAL + 5 * MidiRoutingColumns() - 1;
    }

    FLASHMEM void Randomizer(bool audio = false) {
      static uint8_t cycle = 0;

      if (audio) audio_app.ReInit();

      switch (cycle) {
        case 0:
          // randomize all applets
          for (int ch = 0; ch < APPLET_SLOTS; ++ch) {
            size_t index = random(HEMISPHERE_AVAILABLE_APPLETS);
            SetApplet(HEM_SIDE(ch), index);
#ifdef PEWPEWPEW
            // load random data !!!
            // this will expose critical bugs in data validation ;)
            HS::get_applet(index, ch)->OnDataReceive(uint64_t(random()) << 32 | (uint64_t)random());
#endif
          }
          PokePopup(HS::MESSAGE_POPUP, "Reset/Random");
          break;
        case 3:
          // oops all LFOs
          SetApplet(HEM_SIDE(0), HS::get_applet_index_by_id(7)); // Ebb&LFO
          SetApplet(HEM_SIDE(1), HS::get_applet_index_by_id(89)); // Relabi
          SetApplet(HEM_SIDE(2), HS::get_applet_index_by_id(49)); // VectorLFO
          SetApplet(HEM_SIDE(3), HS::get_applet_index_by_id(49)); // VectorLFO
          PokePopup(HS::MESSAGE_POPUP, "LFOs!");
          break;
        case 2:
          // oops all envelopes
          SetApplet(HEM_SIDE(0), HS::get_applet_index_by_id(8)); // ADSR
          SetApplet(HEM_SIDE(1), HS::get_applet_index_by_id(52)); // VectorEG
          SetApplet(HEM_SIDE(2), HS::get_applet_index_by_id(8)); // ADSR
          SetApplet(HEM_SIDE(3), HS::get_applet_index_by_id(52)); // VectorEG
          PokePopup(HS::MESSAGE_POPUP, "Envelopes!");
          break;
        case 1:
          // oops all quantizers
          SetApplet(HEM_SIDE(0), HS::get_applet_index_by_id(9)); // DualQuant
          SetApplet(HEM_SIDE(1), HS::get_applet_index_by_id(9)); // DualQuant
          SetApplet(HEM_SIDE(2), HS::get_applet_index_by_id(46)); // Squanch
          SetApplet(HEM_SIDE(3), HS::get_applet_index_by_id(46)); // Squanch
          PokePopup(HS::MESSAGE_POPUP, "Quantizers!");
          break;
        case 4:
          // oops all sequencers
          SetApplet(HEM_SIDE(0), HS::get_applet_index_by_id(14)); // SeqX
          SetApplet(HEM_SIDE(1), HS::get_applet_index_by_id(60)); // TB-3PO
          SetApplet(HEM_SIDE(2), HS::get_applet_index_by_id(58)); // Shredder
          SetApplet(HEM_SIDE(3), HS::get_applet_index_by_id(18)); // TwoRings
          PokePopup(HS::MESSAGE_POPUP, "Sequencers!");
          break;
        case 5:
          // oops all clocks
          SetApplet(HEM_SIDE(0), HS::get_applet_index_by_id(6)); // ClockDiv
          SetApplet(HEM_SIDE(1), HS::get_applet_index_by_id(50)); // Metronome
          SetApplet(HEM_SIDE(2), HS::get_applet_index_by_id(72)); // PolyDiv
          SetApplet(HEM_SIDE(3), HS::get_applet_index_by_id(15)); // EuclidX
          PokePopup(HS::MESSAGE_POPUP, "Clocks!");
          break;
      }

      ++cycle %= 6;
    }

    FLASHMEM void ConfigEncoderAction(int h, int dir) {
        if (!isEditing && !preset_cursor) {
          if (h == 0) { // change pages
            config_page += dir;
            config_page = constrain(config_page, LOADSAVE_POPUP, LAST_PAGE);
            if (config_page == LOADSAVE_POPUP) leave_scratch_bank();

            const int cursorpos[] = { 0, LOAD_PRESET, TRIG_LENGTH, TRIGMAP1, QUANT1, MIDIMAP1, MIDI_THRU_SERIAL, SHOWHIDELIST };
            config_cursor = cursorpos[config_page];
          } else if (config_page == SHOWHIDE_APPLETS) {
            showhide_cursor.Scroll(dir);
          } else { // move cursor
            config_cursor = constrain(config_cursor + dir, LOAD_PRESET, MaxCursor());

            SetConfigPageFromCursor();
            if (config_page == LOADSAVE_POPUP) leave_scratch_bank();
          }
          ResetCursor();
          if (config_cursor > RANDOMIZE_PRESET) HS::popup_tick = 0;
          return;
        }

        if (preset_cursor && isEditing) {
          // bank select
          bank_num = constrain(bank_num + dir, 0, 99);
          return;
        }

        switch (config_cursor) {
        case TRIGMAP1:
        case TRIGMAP2:
        case TRIGMAP3:
        case TRIGMAP4:
            if (!EditSelectedInputMap(dir))
              HS::trigmap[config_cursor-TRIGMAP1].ChangeSource(dir);
            break;
        case CVMAP1:
        case CVMAP2:
        case CVMAP3:
        case CVMAP4:
            if (!EditSelectedInputMap(dir))
              HS::cvmap[config_cursor-CVMAP1].ChangeSource(dir);
            break;
        case TRIGMAP5:
        case TRIGMAP6:
        case TRIGMAP7:
        case TRIGMAP8:
            if (!EditSelectedInputMap(dir))
              HS::trigmap[config_cursor-TRIGMAP5 + 4].ChangeSource(dir);
            break;
        case CVMAP5:
        case CVMAP6:
        case CVMAP7:
        case CVMAP8:
            if (!EditSelectedInputMap(dir))
              HS::cvmap[config_cursor-CVMAP5 + 4].ChangeSource(dir);
            break;

        case TRIG_LENGTH:
            HS::trig_length = (uint32_t) constrain( int(HS::trig_length + dir), 1, 127);
            break;
        case PRESET_JUMP_TRIG:
            if (!EditSelectedInputMap(dir))
              jump_trig_.ChangeSource(dir);
            break;
        case MIDI_BEND_RANGE:
            HS::frame.MIDIState.bend_range =
              constrain(HS::frame.MIDIState.bend_range + dir, 0, 36);
            break;
        case MIDI_PC_CHANNEL:
            HS::frame.MIDIState.pc_channel =
              constrain(HS::frame.MIDIState.pc_channel + dir, 0, 17);
            break;
        case MIDI_POLY_MODE:
            HS::frame.MIDIState.poly_mode =
              constrain(HS::frame.MIDIState.poly_mode + dir, 0, HS::MIDIPolyMode::POLY_LAST);
            break;
        case SCREENSAVER_MODE:
            HS::screensaver_mode = constrain(HS::screensaver_mode + dir, 0, SCREENSAVER_MODE_COUNT - 1);
            break;

        case DELETE_PRESET:
        case LOAD_PRESET:
        case SAVE_PRESET:
            if (h == 0) {
              config_cursor = constrain(config_cursor + dir, DELETE_PRESET, SAVE_PRESET);
            } else {
              preset_cursor = constrain(preset_cursor + dir, 1, QUAD_PRESET_COUNT);
            }
            break;
        }
    }
    FLASHMEM void ConfigButtonPush(int h) {
      static uint8_t old_bank_num = 0xff;
        if (preset_cursor) {
            // left enc toggles bank select
            if (0 == h || isEditing) {
              isEditing = !isEditing;
              if (!isEditing) {
                if (old_bank_num != bank_num) SetBank(bank_num);
              } else
                old_bank_num = bank_num;

              return;
            }

            // Save or Load on button push
            switch (config_cursor) {
              case DELETE_PRESET:
                DeletePreset(preset_cursor - 1);
                return; // don't close menu
                break;
              case SAVE_PRESET:
                StoreToPreset(preset_cursor - 1);
                break;
              case LOAD_PRESET:
                QueuePresetLoad(preset_cursor - 1 + (view_state==AUDIO_SETUP)*AUDIO_MAGIC_OFFSET);
                break;
            }

            preset_cursor = 0; // deactivate preset selection
            config_page = HIDE_CONFIG;
            view_state = APPLETS;
            isEditing = false;
            return;
        }

        if (config_page == MIDI_ROUTING_PAGE) {
          ToggleMidiRouting(config_cursor - MIDI_THRU_SERIAL);
          return;
        }

        switch (config_cursor) {
          case RANDOMIZE_PRESET:
            // reset input mappings to defaults
            HS::Init();
            Randomizer(true);
            jump_trig_.Clear();
            config_page = HIDE_CONFIG;
            break;

          case DELETE_PRESET:
          case SAVE_PRESET:
          case LOAD_PRESET:
            preset_cursor = (view_state == AUDIO_SETUP ? audio_preset_id : preset_id) + 1;
            break;

          case AUTO_SAVE:
            HS::auto_save_enabled = !HS::auto_save_enabled;
            break;

          case QUANT1:
          case QUANT2:
          case QUANT3:
          case QUANT4:
          case QUANT5:
          case QUANT6:
          case QUANT7:
          case QUANT8:
            HS::QuantizerEdit(config_cursor - QUANT1);
            break;

          case CVMAP1:
          case CVMAP2:
          case CVMAP3:
          case CVMAP4:
          case CVMAP5:
          case CVMAP6:
          case CVMAP7:
          case CVMAP8:
            if (CheckEditInputMapPress(
                  config_cursor,
                  IndexedInput(CVMAP1, cvmap[0]),
                  IndexedInput(CVMAP2, cvmap[1]),
                  IndexedInput(CVMAP3, cvmap[2]),
                  IndexedInput(CVMAP4, cvmap[3]),
                  IndexedInput(CVMAP5, cvmap[4]),
                  IndexedInput(CVMAP6, cvmap[5]),
                  IndexedInput(CVMAP7, cvmap[6]),
                  IndexedInput(CVMAP8, cvmap[7])
                ))
              break;
          case TRIGMAP1:
          case TRIGMAP2:
          case TRIGMAP3:
          case TRIGMAP4:
          case TRIGMAP5:
          case TRIGMAP6:
          case TRIGMAP7:
          case TRIGMAP8:
            if (CheckEditInputMapPress(
                  config_cursor,
                  IndexedInput(TRIGMAP1, trigmap[0]),
                  IndexedInput(TRIGMAP2, trigmap[1]),
                  IndexedInput(TRIGMAP3, trigmap[2]),
                  IndexedInput(TRIGMAP4, trigmap[3]),
                  IndexedInput(TRIGMAP5, trigmap[4]),
                  IndexedInput(TRIGMAP6, trigmap[5]),
                  IndexedInput(TRIGMAP7, trigmap[6]),
                  IndexedInput(TRIGMAP8, trigmap[7])
                ))
              break;
          case TRIG_LENGTH:
          case MIDI_BEND_RANGE:
          case MIDI_PC_CHANNEL:
          case MIDI_POLY_MODE:
          case SCREENSAVER_MODE:
            isEditing = !isEditing;
            break;

          case PRESET_JUMP_TRIG:
            if (!CheckEditInputMapPress(
                  config_cursor, IndexedInput(PRESET_JUMP_TRIG, jump_trig_)
                ))
              isEditing ^= 1;
            break;

          case CURSOR_MODE:
            HS::cursor_wrap = !HS::cursor_wrap;
            break;

          case AUTO_MIDI:
            HS::frame.autoMIDIOut = !HS::frame.autoMIDIOut;
            break;

          case SHOWHIDELIST:
            if (h == 0) // left encoder inverts selection
            {
              HS::hidden_applets[0] = ~HS::hidden_applets[0];
              HS::hidden_applets[1] = ~HS::hidden_applets[1];
            } else // right encoder toggles current
              HS::showhide_applet(showhide_cursor.cursor_pos());
            break;
          default: {
            // I'm not going to paste 32 different MIDI cursor positions so it's just the default :P
            int midx = constrain(config_cursor - MIDIMAP1, 0, 31);
            HS::MidiMapEdit(midx);
            break;
          }
        }
    }

    FLASHMEM void DrawInputMappings() const {
        gfxHeader("<  Input Mapping    >");
        gfxIcon(25, 13, TR_ICON); gfxIcon(89, 13, TR_ICON);
        gfxIcon(25, 26, CV_ICON); gfxIcon(89, 26, CV_ICON);
        gfxIcon(25, 39, TR_ICON); gfxIcon(89, 39, TR_ICON);
        gfxIcon(25, 52, CV_ICON); gfxIcon(89, 52, CV_ICON);

        for (int ch=0; ch<4; ++ch) {
          // Physical trigger input mappings
          // Physical CV input mappings
          // Top 2 applets
          gfxPrint(4 + ch*32, 15, HS::trigmap[ch].InputName() );
          gfxPrint(4 + ch*32, 28, HS::cvmap[ch].InputName() );

          // Bottom 2 applets
          gfxPrint(4 + ch*32, 41, HS::trigmap[ch + 4].InputName() );
          gfxPrint(4 + ch*32, 54, HS::cvmap[ch + 4].InputName() );
        }

        gfxDottedLine(63, 11, 63, 63); // vert
        gfxDottedLine(0, 38, 127, 38); // horiz

        // Cursor location is within a 4x4 grid
        const int cur_x = (config_cursor-TRIGMAP1) % 4;
        const int cur_y = (config_cursor-TRIGMAP1) / 4;

        gfxCursor(4 + 32*cur_x, 23 + 13*cur_y, 19);

        gfxDisplayInputMapEditor();
    }
    FLASHMEM void DrawQuantizerConfig() const {
        gfxHeader("<  Quantizer Setup  >");

        for (int ch=0; ch<4; ++ch) {
          const int x = 8 + ch*32;

          // 1-4 on top
          gfxPrint(x, 15, "Q");
          gfxPrint(ch + 1);
          gfxLine(x, 23, x + 14, 23);
          gfxLine(x + 14, 13, x + 14, 23);

          const bool upper = config_cursor < QUANT5;
          const int ch_view = upper ? ch : ch + 4;
          auto &q = q_engine[ch_view];

          gfxIcon(x + 3, upper? 25 : 45, upper? UP_BTN_ICON : DOWN_BTN_ICON);

          // Scale
          gfxPrint(x - 3, 30, OC::scale_names_short[ q.scale ]);

          // Root Note + Octave
          gfxPrint(x - 3, 40, OC::Strings::note_names[ q.root_note ]);
          if (q.octave >= 0) gfxPrint("+");
          gfxPrint(q.octave);

          // 5-8 on bottom
          gfxPrint(x, 55, "Q");
          gfxPrint(ch + 5);
          gfxLine(x, 53, x + 14, 53);
          gfxLine(x + 14, 53, x + 14, 63);
        }

        switch (config_cursor) {
        case QUANT1:
        case QUANT2:
        case QUANT3:
        case QUANT4:
          gfxIcon( 32*(config_cursor-QUANT1), 15, RIGHT_ICON);
          break;
        case QUANT5:
        case QUANT6:
        case QUANT7:
        case QUANT8:
          gfxIcon( 32*(config_cursor-QUANT5), 55, RIGHT_ICON);
          break;
        }
    }

    FLASHMEM void DrawConfigMenu() const {
        // --- Config Selection
        gfxHeader("< General Settings  >");
        const int NUM_ROWS = TRIGMAP1 - TRIG_LENGTH; // lol weird
        const int SHOW_ROWS = 6; // originally 5
        const int ROW_HEIGHT = 8; // originally 10

        int scroll_top = config_cursor - TRIG_LENGTH - 2;
        CONSTRAIN(scroll_top, 0, NUM_ROWS - SHOW_ROWS);

        // Draw 6 visible rows from scroll_top (scroll_top is a row index)
        for (int i = 0; i < SHOW_ROWS; ++i) {
            int row = scroll_top + i;
            if (row >= NUM_ROWS) break;
            HS::DrawConfigRow(
              row,
              15 + i * ROW_HEIGHT,
              (config_cursor - TRIG_LENGTH) == row,
              EditMode()
            );
        }

        // Scroll arrows
        if (scroll_top > 0)
            gfxIcon(121, 14, UP_ICON);
        if (scroll_top + SHOW_ROWS < NUM_ROWS)
            gfxIcon(121, 56, DOWN_ICON);

        gfxDisplayInputMapEditor();
    }

    bool isValidPreset(int id) const {
      uint64_t data;
      return PhzConfig::getValue(id << 11 | APPLET_METADATA_KEY, data);
    }
    const uint8_t* GetAppletIcon(int id, size_t h) const {
      uint64_t data = 0;
      PhzConfig::getValue(id << 11 | APPLET_METADATA_KEY, data);
      int idx = HS::get_applet_index_by_id( Unpack(data, PackLocation{h*8, 8}) );
      return HS::get_applet_icon(idx);
    }
    const char* GetAppletName(int id, size_t h) const {
      uint64_t data = 0;
      PhzConfig::getValue(id << 11 | APPLET_METADATA_KEY, data);
      int idx = HS::get_applet_index_by_id( Unpack(data, PackLocation{h*8, 8}) );
      return HS::get_applet_name(idx);
    }
    FLASHMEM void DrawPresetSelector() const {
        const char * const hdrtxt[] = { "DEL!", "Load", "Save", "???" };
        gfxHeader(hdrtxt[config_cursor]);
        if (config_cursor == 1)
          gfxPrint(30, 1, view_state == AUDIO_SETUP ? "Audio:" : "CV:");
        else
          gfxPrint(30, 1, "Preset:");
        gfxPrint(78, 1, "Bank# ");
        gfxPrint(bank_num);
        if (!SDcard_Ready) gfxInvert(78, 0, 30, 9);

        // bank select cursor
        if (isEditing) {
          gfxIcon(114, 11, UP_ICON);
          return;
        }

        // Draw preset list
        gfxDottedLine(16, 11, 16, 63);
        int y = 5 + constrain(preset_cursor,1,5)*10;
        gfxIcon(0, y, RIGHT_ICON);
        const int top = constrain(preset_cursor - 4, 1, QUAD_PRESET_COUNT) - 1;
        y = 15;
        for (int i = top; i < QUAD_PRESET_COUNT && i < top + 5; ++i)
        {
            if (i == preset_id)
              gfxIcon(8, y, ZAP_ICON);
            else
              gfxPrint(8, y, OC::Strings::capital_letters[i]);

            if (!isValidPreset(i))
                gfxPrint(18, y, "(empty)");
            else {
                gfxIcon(18, y, GetAppletIcon(i, LEFT_HEMISPHERE));
                gfxPrint(26, y, GetAppletName(i, LEFT_HEMISPHERE));
                gfxPrint(", ");
                gfxPrint(GetAppletName(i, RIGHT_HEMISPHERE));
                gfxIcon(120, y, GetAppletIcon(i, RIGHT_HEMISPHERE), true);
            }

            y += 10;
        }
    }
};

////////////////////////////////////////////////////////////////////////////////
//// O_C App Functions
////////////////////////////////////////////////////////////////////////////////

// App stubs
FLASHMEM void AppQuadrants::Init() {
    BaseStart();
}

size_t AppQuadrants::SaveAppData(util::StreamBufferWriter &stream_buffer) const {
  return 0;
}
size_t AppQuadrants::RestoreAppData(util::StreamBufferReader &stream_buffer) {
  return 0;
}

void AppQuadrants::Process(OC::IOFrame *ioframe) {
  BaseController(ioframe);
}
void AppQuadrants::GetIOConfig(OC::IOConfig &ioconfig) const
{
  using namespace OC;
  ioconfig.digital_inputs[DIGITAL_INPUT_1].set("TR1");
  ioconfig.digital_inputs[DIGITAL_INPUT_2].set("TR2");
  ioconfig.digital_inputs[DIGITAL_INPUT_3].set("TR3");
  ioconfig.digital_inputs[DIGITAL_INPUT_4].set("TR4");

  ioconfig.cv[0].set("CV1");
  ioconfig.cv[1].set("CV2");
  ioconfig.cv[2].set("CV3");
  ioconfig.cv[3].set("CV4");
  ioconfig.cv[4].set("CV5");
  ioconfig.cv[5].set("CV6");
  ioconfig.cv[6].set("CV7");
  ioconfig.cv[7].set("CV8");

  ioconfig.outputs[0].set("Out A", OUTPUT_MODE_PITCH);
  ioconfig.outputs[1].set("Out B", OUTPUT_MODE_PITCH);
  ioconfig.outputs[2].set("Out C", OUTPUT_MODE_PITCH);
  ioconfig.outputs[3].set("Out D", OUTPUT_MODE_PITCH);
  ioconfig.outputs[4].set("Out E", OUTPUT_MODE_PITCH);
  ioconfig.outputs[5].set("Out F", OUTPUT_MODE_PITCH);
  ioconfig.outputs[6].set("Out G", OUTPUT_MODE_PITCH);
  ioconfig.outputs[7].set("Out H", OUTPUT_MODE_PITCH);
}

FLASHMEM void AppQuadrants::HandleAppEvent(OC::AppEvent event) {
    switch (event) {
    case OC::APP_EVENT_RESUME:
        Resume();
        break;

    case OC::APP_EVENT_SCREENSAVER_ON:
    case OC::APP_EVENT_SUSPEND:
        Suspend();
        break;

    case OC::APP_EVENT_FLUSH:
        if (preset_id >= 0) {
            return_to_scratch();
            StoreToPreset(preset_id);
            PhzConfig::setValue(253, (uint64_t)preset_id); // read by PresetEngine
        }
        break;

    default: break;
    }
}

void AppQuadrants::Loop() {
    audio_app.mainloop();
    track_modified();
}

FLASHMEM __attribute__((noinline)) uint32_t AppQuadrants::state_fingerprint() {
    uint32_t h = 2166136261u;
    auto mix = [&h](uint64_t v) {
      for (int i = 0; i < 8; ++i) { h ^= (uint8_t)(v >> (i * 8)); h *= 16777619u; }
    };
    ForEachPresetValue(0, [&mix](uint16_t key, uint64_t value) { mix(key); mix(value); });
    audio_app.ForEachPresetValue(mix);
    return h;
}

FLASHMEM __attribute__((noinline)) void AppQuadrants::track_modified() {
    if (!NorthernLightModular) return;
    const uint32_t now = millis();

    const uint32_t ops = OC::PresetEngine::OpCount();
    if (ops != fp_seen_ops) {
      fp_seen_ops = ops;
      const bool ok = OC::PresetEngine::LastWasSave()
                        ? OC::PresetEngine::LastSaveOk()
                        : OC::PresetEngine::LastRecallError() == nullptr;
      if (ok) note_preset_synced();
    }

    if (now - fp_last_check < kFpCheckMs) return;
    fp_last_check = now;

    const uint32_t fp = state_fingerprint();
    if (fp_rebase_at && (int32_t)(now - fp_rebase_at) >= 0) {
      fp_baseline = fp;
      fp_valid = true;
      fp_rebase_at = 0;
    }
    preset_modified = fp_valid && !fp_rebase_at && fp != fp_baseline;
}

FLASHMEM void AppQuadrants::DrawMenu() const {
    View();
}

void AppQuadrants::DrawScreensaver() const {
    switch (HS::screensaver_mode) {
    case SCREEN_ZIPS:
    case SCREEN_STARS:
    case SCREEN_ZAPS:
        ZapScreensaver(screensaver_mode - SCREEN_ZAPS);
        break;
    case SCREEN_SCOPE: // output scope
        OC::scope_render();
        break;
    case SCREEN_METERS:
        BaseScreensaver(true); // show note names
        break;
    case SCREEN_BEATS:
        BeatCounterScreensaver();
        break;
    default: break; // blank screen
    }
}
void AppQuadrants::DrawDebugInfo() const {
  if (HS::error_text) {
    gfxPrint(0, 10, HS::error_text);
  }
}

FLASHMEM
void AppQuadrants::HandleButtonEvent(const UI::Event &event) {
    last_mask = mask;
    mask = event.mask;
    /*SERIAL_PRINTLN(*/
    /*  "mask=%d type=%d value=%d control=%d last_mask=%d",*/
    /*  event.mask, event.type, event.value, event.control,*/
    /*  last_mask*/
    /*);*/

    if (AUDIO_SETUP == view_state && !clock_overlay && !preset_cursor && !config_page) {
      // --- a few combos also work in Audio view...
      if (CheckButtonCombos(event)) {
        select_mode = -1;
        isEditing = false;
        ClearEditInputMap();
        OC::ui.SetButtonIgnoreMask(event.mask); // ignore release and long-press
        return;
      }

      // pass thru "normal" buttons to audio subapp
      if ((event.control == OC::CONTROL_BUTTON_L
           || event.control == OC::CONTROL_BUTTON_R)) {
        audio_app.HandleEncoderButtonEvent(event);
        return;
      }
      if (event.control == OC::CONTROL_BUTTON_X
          || event.control == OC::CONTROL_BUTTON_Y
          || event.control == OC::CONTROL_BUTTON_A
          || event.control == OC::CONTROL_BUTTON_B) {
        // this one can return true to exit audio view
        if (audio_app.HandleButtonEvent(event))
          view_state = APPLETS;
        return;
      }
    }

    if (CheckButtonCombo(OC::CONTROL_BUTTON_A | OC::CONTROL_BUTTON_Y) ||
        CheckButtonCombo(OC::CONTROL_BUTTON_X | OC::CONTROL_BUTTON_B)) {
      view_state = OVERVIEW;
      OC::ui.SetButtonIgnoreMask(event.mask);
      return;
    }

    switch (event.type) {
    case UI::EVENT_MISC:
        if (event.control == UI::MISC_PRESET_LOAD) {
          // external events like MIDI ProgChange load both CV and Audio
          QueuePresetLoad(event.value + AUDIO_MAGIC_OFFSET*2);
        }
        if (event.control == UI::MISC_PRESET_SAVE) StoreToPreset(event.value);
        break;

    case UI::EVENT_BUTTON_DOWN:

      // Quantizer popup editor intercepts everything on-press
      if (HS::q_edit) {
        if (event.control == OC::CONTROL_BUTTON_B)
          HS::NudgeOctave(HS::qview, 1);
        else if (event.control == OC::CONTROL_BUTTON_A)
          HS::NudgeOctave(HS::qview, -1);
        else {
          HS::q_edit = 0;
          HS::popup_tick = 0;
          select_mode = -1;
        }

        OC::ui.SetButtonIgnoreMask(event.mask);
        break;
      }
      if (HS::midi_edit) {
        if (event.control == OC::CONTROL_BUTTON_A) {
          mview = constrain(mview - 1, 0, MIDIMAP_MAX-1);
          config_cursor = MIDIMAP1 + mview;
        } else if (event.control == OC::CONTROL_BUTTON_B) {
          mview = constrain(mview + 1, 0, MIDIMAP_MAX-1);
          config_cursor = MIDIMAP1 + mview;
        } else if (event.control == OC::CONTROL_BUTTON_Z) {
          frame.MIDIState.mapping[mview].AutoLearn();
          frame.MIDIState.UpdateMidiChannelFilter();
        } else {
          HS::midi_edit = 0;
          HS::popup_tick = 0;
          select_mode = -1;
        }
        OC::ui.SetButtonIgnoreMask(event.mask);
        break;
      }

      if (event.control == OC::CONTROL_BUTTON_L ||
          event.control == OC::CONTROL_BUTTON_R)
      {
          if (clock_overlay) {
            ClockSetup_instance.OnButtonPress();
          } else
            DelegateEncoderPush(event);
          // ignore long-press to prevent Main Menu >:)
          //OC::ui.SetButtonIgnoreMask();
      } else if (
        event.control == OC::CONTROL_BUTTON_A ||
        event.control == OC::CONTROL_BUTTON_B ||
        event.control == OC::CONTROL_BUTTON_X ||
        event.control == OC::CONTROL_BUTTON_Y)
      {
          if (CheckButtonCombos(event)) {
            select_mode = -1;
            isEditing = false;
            ClearEditInputMap();
            OC::ui.SetButtonIgnoreMask(event.mask); // ignore release and long-press
          } else {
            const HEM_SIDE slot = ButtonToSlot(event);
            // cancel other view layers
            if (view_state != APPLETS && view_state != APPLET_FULLSCREEN
                && view_state != OVERVIEW) {
              view_state = APPLETS;
              OC::ui.SetButtonIgnoreMask(event.mask);
              break;
            }
            // A/B/X/Y buttons becomes aux button while editing a param
            if (SlotIsVisible(slot) && active_applet[slot]->EditMode()) {
              active_applet[slot]->AuxButton();
              OC::ui.SetButtonIgnoreMask(event.mask);
              break;
            }

            if (HS::get_tick() - click_tick < HEMISPHERE_DOUBLE_CLICK_TIME
                && (slot == first_click))
            {
                // This is a double-click on one button.
                SetAppletConfig(slot);
                click_tick = 0;
                OC::ui.SetButtonIgnoreMask(event.mask); // ignore button release
                return;
            }

            // -- Single click
            // If a help screen is already selected, and the button is for
            // the opposite one, go to the other help screen
            if (view_state == APPLET_CONFIG) {
                if (zoom_slot != slot) SetAppletConfig(slot);
                else ExitFullScreen(); // Exit if same button is clicked
                OC::ui.SetButtonIgnoreMask(event.mask); // ignore release
            }
            if (view_state == OVERVIEW) {
              // TODO: what do A/B/X/Y do in the Overview? modifiers?
            }

            // mark this single click
            click_tick = HS::get_tick();
            first_click = slot;
          }
      }

      break;

    case UI::EVENT_BUTTON_PRESS:
      // A/B/X/Y switch to corresponding applet on release
      if (event.control == OC::CONTROL_BUTTON_A ||
          event.control == OC::CONTROL_BUTTON_B ||
          event.control == OC::CONTROL_BUTTON_X ||
          event.control == OC::CONTROL_BUTTON_Y)
      {
        HEM_SIDE slot = ButtonToSlot(event);
        if (slot == zoom_slot && (view_state == APPLET_FULLSCREEN || view_state == APPLET_CONFIG))
          view_state = APPLETS;

        if (view_state == OVERVIEW) {
          // jump to applet view on release
          SetFullScreen(slot);
        } else
          SwitchToSlot(slot);
      }
      // Z-button acts on release, either short or long
      if (event.control == OC::CONTROL_BUTTON_Z) {
        ToggleClockRun();
      }
      break;
    case UI::EVENT_BUTTON_LONG_RELEASE:
      // Z-button acts on release, either short or long
      if (event.control == OC::CONTROL_BUTTON_Z) {
        ToggleClockRun();
      }

      // long-press corner button to enter applet full-screen
      if (event.control == OC::CONTROL_BUTTON_A ||
          event.control == OC::CONTROL_BUTTON_B ||
          event.control == OC::CONTROL_BUTTON_X ||
          event.control == OC::CONTROL_BUTTON_Y)
      {
        HEM_SIDE slot = ButtonToSlot(event);
        if (view_state == APPLET_FULLSCREEN && slot == zoom_slot)
          view_state = APPLETS;
        else {
          SetFullScreen(slot);
        }
      }
      // ignore all other button release events
      break;

    case UI::EVENT_BUTTON_LONG_PRESS:
      if (event.control == OC::CONTROL_BUTTON_Z) {
        // TODO: show a menu when Z is held long enough
        // - encoder can change selected Z action
      }
      break;

    default: break;
    }
}

FLASHMEM
void AppQuadrants::HandleEncoderEvent(const UI::Event &event) {
    DelegateEncoderMovement(event);
}

FLASHMEM
void AppQuadrants::StoreToPreset(int id) {
  if (id < 0 || id >= QUAD_PRESET_COUNT) return;
  store_to_preset(id);
}
FLASHMEM
void AppQuadrants::LoadFromPreset(int id) {
  if (id >= AUDIO_MAGIC_OFFSET * 2 && id - AUDIO_MAGIC_OFFSET * 2 < QUAD_PRESET_COUNT) {
    // load both
    load_audio(id - AUDIO_MAGIC_OFFSET * 2);
    load_from_preset(id - AUDIO_MAGIC_OFFSET * 2);
    return;
  }
  if (id >= AUDIO_MAGIC_OFFSET && id - AUDIO_MAGIC_OFFSET < QUAD_PRESET_COUNT) {
    // audio only
    load_audio(id - AUDIO_MAGIC_OFFSET);
    return;
  }
  if (id < 0 || id >= QUAD_PRESET_COUNT) return;
  // CV only
  load_from_preset(id);
}
