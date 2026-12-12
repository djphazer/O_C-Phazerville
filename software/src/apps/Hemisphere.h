// Copyright (c) 2018, Jason Justian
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

// The settings specify the selected applets, and 64 bits of data for each applet,
// plus 64 bits of data for the ClockSetup applet (which includes some misc config).
// TRIGMAP and CVMAP are packed nibbles.
// This is the structure of a HemispherePreset in eeprom.
enum HEMISPHERE_SETTINGS {
    HEMISPHERE_SELECTED_LEFT_ID,
    HEMISPHERE_SELECTED_RIGHT_ID,
    HEMISPHERE_LEFT_DATA_B1,
    HEMISPHERE_LEFT_DATA_B2,
    HEMISPHERE_LEFT_DATA_B3,
    HEMISPHERE_LEFT_DATA_B4,
    HEMISPHERE_RIGHT_DATA_B1,
    HEMISPHERE_RIGHT_DATA_B2,
    HEMISPHERE_RIGHT_DATA_B3,
    HEMISPHERE_RIGHT_DATA_B4,
    HEMISPHERE_CLOCK_DATA1,
    HEMISPHERE_CLOCK_DATA2,
    HEMISPHERE_CLOCK_DATA3,
    HEMISPHERE_CLOCK_DATA4,
    HEMISPHERE_TRIGMAP,
    HEMISPHERE_CVMAP,
    HEMISPHERE_GLOBALS,
    HEMISPHERE_SETTINGS_COUNT
};

// TODO: consider separate, smaller files - this could get slow
static constexpr int HEM_NR_OF_PRESETS = 50;
static const char* const PRESET_FILENAME = "HEM_PRESETS.DAT";

using namespace HS;

void ReceiveManagerSysEx();

OC_APP_CLASS(AppHemisphere, TWOCCS("HS"), "Hemisphere", "Applets"),
  public HSApplication {
public:
  OC_APP_INTERFACE_DECLARE(AppHemisphere, 0);

    void Start() {
        select_mode = -1; // Not selecting
        preset_id = -1;
        queued_preset = -1;
        preset_cursor = 0;
        my_applet[0] = next_applet[0] = -1;
        my_applet[1] = next_applet[1] = -1;

        config_cursor = 0;
        config_page = 0;
        dummy_count = 0;

        zoom_cursor = ZOOM_PICK_APPLET;
        copy_src = -1;
        view_state = APPLETS;
        click_tick = 0;
        first_click = -1;

        zoom_slot = -1;
        clock_setup = 0;

        SetApplet(LEFT_HEMISPHERE, HS::get_applet_index_by_id(18)); // DualTM
        SetApplet(RIGHT_HEMISPHERE, HS::get_applet_index_by_id(15)); // EuclidX
    }

    void Resume() {
        // This loads only from LFS, assuming Hemisphere is only used on T40 without SD cards...
        if (PhzConfig::load_config(PRESET_FILENAME))
          LoadGlobals();

        if (preset_id < 0)
          LoadFromPreset(0);
    }
    void Suspend() {
        if (HS::auto_save_enabled)
            StoreToPreset(preset_id);
    }

    // lower 9 bits of PhzConfig KEY
    enum PresetDataKeys : uint16_t {
        // preset data, 0-99
        APPLET_METADATA_KEY = 0, // applet ids
        CLOCK_DATA_KEY = 1,
        GLOBALS_KEY = 2,
        OLD_INPUT_MAP_KEY = 3,

        OUTSKIP_KEY = 4,
        OLD_TRIGMAP_KEY = 5, // 4 x 16-bit DigitalInputMap
        CVMAP_KEY = 6, // 4 x 16-bit CVInputMap

        OUTSLEW_KEY = 7,

        OUTATTEN_KEY = 8,
        INSKIP_KEY = 9,

        APPLET_L_DATA_KEY = 10,
        APPLET_R_DATA_KEY = 11,

        TRIGMAP_KEY = 20, // 4 x 32-bit DigitalInputMap

        // globals, 100-500
        FILTERMASK1_KEY = 100,
        FILTERMASK2_KEY = 101,

        PC_CHANNEL_KEY = 110,
        PRESET_JUMP_KEY = 111,

        MIDI_MAPS_KEY  = 150, // + 0..32

        Q_ENGINE_KEY   = 200, // + slot number

        // 300-500 = Sequences (aka Patterns)
        SEQUENCES_KEY  = 300, // + blob index

        VERSION_KEY = 0xFFFF
    };

    void StoreToPreset(int id, bool skip_eeprom = false) {
      if (id < 0 || id >= HEM_NR_OF_PRESETS) return;
        uint16_t preset_key = id << 9;

        // clock data
        clock_data = ClockSetup_instance.OnDataRequest();
        PhzConfig::setValue(preset_key | CLOCK_DATA_KEY, clock_data);

        // vague globals
        global_data = ClockSetup_instance.GetGlobals();
        PhzConfig::setValue(preset_key | GLOBALS_KEY, global_data);

        uint64_t data = 0;
        // Input Mappings
        data = PackPackables(HS::trigmap[0], HS::trigmap[1]);
        PhzConfig::setValue(preset_key | TRIGMAP_KEY, data);
        data = PackPackables(HS::trigmap[2], HS::trigmap[3]);
        PhzConfig::setValue(preset_key | (TRIGMAP_KEY + 1), data);

        data = PackPackables(HS::cvmap[0], HS::cvmap[1], HS::cvmap[2], HS::cvmap[3]);
        PhzConfig::setValue(preset_key | CVMAP_KEY, data);

        data = 0;
        for (size_t i = 0; i < DAC_CHANNEL_COUNT; ++i) {
          Pack(data, PackLocation{i*8, 8}, HS::frame.clockinskip[i]);
        }
        PhzConfig::setValue(preset_key | INSKIP_KEY, data);
        data = 0;
        for (size_t i = 0; i < DAC_CHANNEL_COUNT; ++i) {
          Pack(data, PackLocation{i*8, 8}, HS::frame.clockoutskip[i]);
        }
        PhzConfig::setValue(preset_key | OUTSKIP_KEY, data);
        data = 0;
        for (size_t i = 0; i < DAC_CHANNEL_COUNT; ++i) {
          Pack(data, PackLocation{i*8, 8}, HS::frame.output_slew[i]);
        }
        PhzConfig::setValue(preset_key | OUTSLEW_KEY, data);
        data = 0;
        for (size_t i = 0; i < DAC_CHANNEL_COUNT; ++i) {
          Pack(data, PackLocation{i*8, 8}, static_cast<uint8_t>(HS::frame.output_atten[i]));
        }
        PhzConfig::setValue(preset_key | OUTATTEN_KEY, data);

        data = 0;
        for (size_t h = 0; h < 2; h++)
        {
            int index = my_applet[h];
            Pack(data, PackLocation{h*8,8}, appletIds[index]);

            // applet data
            applet_data[h] = HS::get_applet(index, HEM_SIDE(h))->OnDataRequest();
            PhzConfig::setValue(preset_key | (APPLET_L_DATA_KEY + h), applet_data[h]);
        }

        // applet ids, and maybe some other stuff?
        PhzConfig::setValue(preset_key | APPLET_METADATA_KEY, data);

        // -- Globals (per file) --
        PhzConfig::setValue(FILTERMASK1_KEY, HS::hidden_applets[0]);
        PhzConfig::setValue(FILTERMASK2_KEY, HS::hidden_applets[1]);

        PhzConfig::setValue(PC_CHANNEL_KEY, HS::frame.MIDIState.pc_channel);

        data = PackPackables(jump_trig_);
        PhzConfig::setValue(PRESET_JUMP_KEY, data);

        // Global quantizer settings
        for (size_t qslot = 0; qslot < QUANT_CHANNEL_COUNT; ++qslot) {
          /* TODO
            int8_t offset;
            int16_t scale_factor; // precision of 0.01% as an offset from 100%
            int8_t transpose; // in semitones
          */
          auto &q = q_engine[qslot];
          data = PackPackables(
              q.scale,
              q.octave,
              q.root_note,
              q.mask
              );
          PhzConfig::setValue(Q_ENGINE_KEY + qslot, data);
        }

        // Global MIDI Maps
        for (size_t midx = 0; midx < MIDIMAP_MAX; ++midx) {
          data = PackPackables(frame.MIDIState.mapping[midx]);
          PhzConfig::setValue(MIDI_MAPS_KEY + midx, data);
        }

        // User Patterns aka Sequences
        for (size_t i = 0; i < OC::Patterns::PATTERN_USER_COUNT; ++i) {
          data = 0;
          for (size_t step = 0; step < ARRAY_SIZE(OC::Pattern::notes); ++step) {
            Pack(data, PackLocation{(step & 0x3)*16, 16}, (uint16_t)OC::user_patterns[i].notes[step]);
            if ((step & 0x3) == 0x3) {
              PhzConfig::setValue(SEQUENCES_KEY + ((i << 2) | (step >> 2)), data);
              data = 0;
            }
          }
        }

        if (PhzConfig::save_config(PRESET_FILENAME))
          PokePopup(HS::MESSAGE_POPUP, "PRESET SAVED!");
        preset_id = id;
    }
    void LoadFromPreset(int id) {
      if (id < 0 || id >= HEM_NR_OF_PRESETS) return;

        preset_id = id;
        // T4.x uses a LittleFS file via PhzConfig
        uint16_t preset_key = id << 9;
        uint64_t data;

        // applet ids + misc
        if (!PhzConfig::getValue(preset_key | APPLET_METADATA_KEY, data)) return;
        if (!data) return;

        for (size_t h = 0; h < 2; h++)
        {
            int index = HS::get_applet_index_by_id( Unpack(data, PackLocation{h*8, 8}) );

            // applet data
            PhzConfig::getValue(preset_key | (APPLET_L_DATA_KEY + h), applet_data[h]);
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
          UnpackPackables(data, HS::trigmap[0], HS::trigmap[1]);
          PhzConfig::getValue(preset_key | (TRIGMAP_KEY + 1), data);
          UnpackPackables(data, HS::trigmap[2], HS::trigmap[3]);
        } else if (PhzConfig::getValue(preset_key | OLD_TRIGMAP_KEY, data)) {
          // migrate from v1.x
          uint16_t mapdata[4];
          UnpackPackables(data, mapdata[0], mapdata[1], mapdata[2], mapdata[3]);
          HS::trigmap[0].Unpack(mapdata[0]);
          HS::trigmap[1].Unpack(mapdata[1]);
          HS::trigmap[2].Unpack(mapdata[2]);
          HS::trigmap[3].Unpack(mapdata[3]);
        }

        if (PhzConfig::getValue(preset_key | CVMAP_KEY, data)) {
          UnpackPackables(data, HS::cvmap[0], HS::cvmap[1], HS::cvmap[2], HS::cvmap[3]);

          PhzConfig::getValue(preset_key | OUTSKIP_KEY, data);
          for (size_t i = 0; i < DAC_CHANNEL_COUNT; ++i)
          {
            HS::frame.clockoutskip[i] = Unpack(data, PackLocation{i*8, 8});
          }
        }

        data = 0;
        PhzConfig::getValue(preset_key | INSKIP_KEY, data);
        for (size_t i = 0; i < DAC_CHANNEL_COUNT; ++i)
        {
          HS::frame.clockinskip[i] = Unpack(data, PackLocation{i*8, 8});
        }

        PhzConfig::getValue(preset_key | OUTSLEW_KEY, data);
        for (size_t i = 0; i < DAC_CHANNEL_COUNT; ++i)
        {
          HS::frame.output_slew[i] = Unpack(data, PackLocation{i*8, 8});
        }

        const bool has_output_atten = PhzConfig::getValue(preset_key | OUTATTEN_KEY, data);
        for (size_t i = 0; i < DAC_CHANNEL_COUNT; ++i)
        {
          HS::frame.output_atten[i] = has_output_atten ? Unpack(data, PackLocation{i*8, 8}) : 60;
        }

        PokePopup(PRESET_POPUP, OC::Strings::capital_letters[id]);
    }

    void LoadGlobals() {
        // --- Global stuff ---
        // (per file, not per preset)
        PhzConfig::getValue(FILTERMASK1_KEY, HS::hidden_applets[0]);
        PhzConfig::getValue(FILTERMASK2_KEY, HS::hidden_applets[1]);

        uint64_t data;
        if (PhzConfig::getValue(PC_CHANNEL_KEY, data)) HS::frame.MIDIState.pc_channel = (uint8_t) data;

        if (PhzConfig::getValue(PRESET_JUMP_KEY, data))
          UnpackPackables(data, jump_trig_);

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
        queued_preset = -1;
      }
    }
    void QueuePresetLoad(int slot) {
      if (HS::clock_m.IsRunning()) {
        queued_preset = slot;
        HS::clock_m.BeatSync([this]() { ProcessQueue(); });
      } else
        LoadFromPreset(slot);
    }
    void JumpToNextPreset() {
      int next_id = preset_id + 1;
      while (!isValidPreset(next_id) && next_id != preset_id) {
        ++next_id %= HEM_NR_OF_PRESETS;
      }
      if (next_id != preset_id)
        QueuePresetLoad(next_id);
    }

    // does not modify the preset, only the manager
    void SetApplet(HEM_SIDE hemisphere, int index) {
        if (index == my_applet[hemisphere]) return;
        /*noInterrupts();*/
        int oldidx = my_applet[hemisphere];
        HS::get_applet(index, hemisphere)->BaseStart(hemisphere);
        next_applet[hemisphere] = my_applet[hemisphere] = index;
        if (oldidx >= 0 && oldidx < HEMISPHERE_AVAILABLE_APPLETS)
          HS::get_applet(oldidx, hemisphere)->Unload();
        /*interrupts();*/
    }
    void ChangeApplet(HEM_SIDE h, int dir) {
        int index = HS::get_next_applet_index(next_applet[h], dir);
        next_applet[h] = index;
    }

    void Controller() {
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
        for (int h = 0; h < 2; h++)
        {
            int index = my_applet[h];

            if (HS::clock_m.auto_reset)
                HS::get_applet(index, HEM_SIDE(h))->Reset();

            HS::get_applet(index, HEM_SIDE(h))->Controller();
        }
        HemisphereApplet::ProcessCursors();
    }

    FLASHMEM void DrawFullScreen() const {
      // applet UI view, fullscreen and parked
      HS::get_applet(my_applet[zoom_slot], HEM_SIDE(zoom_slot))->BaseView(true, true);
      // a helpful arrow
      gfxIcon(64 - 8*(zoom_slot & 1), 1, DOWN_ICON, true);
    }
    FLASHMEM void DrawAppletConfig() const {
      if (select_mode == zoom_slot) {
        showhide_cursor.Scroll(next_applet[zoom_slot] - showhide_cursor.cursor_pos());
        DrawAppletList(CursorBlink());
        // dotted screen border during applet select
        gfxFrame(0, 0, 128, 64, true);
        return;
      }

      // applet UI view, fullscreen, not parked
      HS::get_applet(my_applet[zoom_slot], HEM_SIDE(zoom_slot))->BaseView(true, false);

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

    void View() const {
        bool draw_applets = true;

        if (preset_cursor) {
          DrawPresetSelector();
          draw_applets = false;
        }
        else if (view_state == CONFIG_MENU) {
          switch(config_page) {
          case LOADSAVE_POPUP:
            PokePopup(MENU_POPUP);
            // but still draw the applets
            break;

          case INPUT_SETTINGS:
            DrawInputMappings();
            draw_applets = false;
            break;

          case QUANTIZER_SETTINGS:
            DrawQuantizerConfig();
            draw_applets = false;
            break;

          case CONFIG_SETTINGS:
            DrawConfigMenu();
            draw_applets = false;
            break;

          case MIDI_MAPS:
            DrawMidiMaps(config_cursor - MIDIMAP1);
            draw_applets = false;
            break;

          case SHOWHIDE_APPLETS:
            DrawAppletList();
            draw_applets = false;
            break;
          }
        }

        if (HS::q_edit)
          PokePopup(QUANTIZER_POPUP);
        else if (HS::midi_edit)
          PokePopup(MIDI_POPUP);

        if (draw_applets) {
          if (view_state == APPLET_FULLSCREEN) {
            DrawFullScreen();
          } else if (view_state == APPLET_CONFIG) {
            DrawAppletConfig();
          } else {
            for (int h = 0; h < 2; h++)
            {
                int index = my_applet[h];
                HS::get_applet(index, HEM_SIDE(h))->BaseView();
            }

            if (select_mode == LEFT_HEMISPHERE) graphics.drawFrame(0, 0, 64, 64);
            if (select_mode == RIGHT_HEMISPHERE) graphics.drawFrame(64, 0, 64, 64);

            // vertical separator
            graphics.drawLine(63, 0, 63, 63, 2);
          }

          // clock screen is an overlay
          if (clock_setup) {
            ClockSetup_instance.View();
          } else {
            ClockSetup_instance.DrawIndicator();
          }
        }

        // Overlay popup Load/Save menu last
        if (HS::popup_type == HS::MENU_POPUP &&
            HS::get_tick() - HS::popup_tick < HS::popup_duration) {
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
      HS::get_applet(my_applet[slot], slot)->Restart();
      HS::PokePopup(HS::MESSAGE_POPUP, "Applet Reset!");
    }
    void AppletCopy(HEM_SIDE slot) {
      copy_src = slot;
      HS::PokePopup(HS::MESSAGE_POPUP, "Applet Copied!");
    }
    void AppletPaste(int slot) {
      if (slot == copy_src || copy_src < 0 || copy_src > RIGHT_HEMISPHERE) return;
      SetApplet(HEM_SIDE(slot), my_applet[copy_src]);
      HS::get_applet(my_applet[slot], HEM_SIDE(slot))->OnDataReceive(HS::get_applet(my_applet[copy_src], HEM_SIDE(copy_src))->OnDataRequest());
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

    void DelegateEncoderPush(const UI::Event &event) {
        bool down = (event.type == UI::EVENT_BUTTON_DOWN);
        HEM_SIDE h = (event.control == OC::CONTROL_BUTTON_L) ? LEFT_HEMISPHERE : RIGHT_HEMISPHERE;

        if (view_state == CONFIG_MENU) {
            // button release for config screen
            if (!down) ConfigButtonPush(h);
            return;
        }

        // button down
        if (down) {
            // Clock Setup is more immediate for manual triggers
            if (clock_setup) ClockSetup_instance.OnButtonPress();
            // TODO: consider a new OnButtonDown handler for applets
            return;
        }

        // button release
        if (view_state == APPLET_FULLSCREEN) {
          HS::get_applet(my_applet[zoom_slot], HEM_SIDE(zoom_slot))->OnButtonPress();
          return;
        }
        if (view_state == APPLET_CONFIG) {
          switch (zoom_cursor) {
            case ZOOM_RESET:
              AppletRestart(HEM_SIDE(zoom_slot));
              ExitFullScreen();
              break;
            case ZOOM_COPY:
              AppletCopy(HEM_SIDE(zoom_slot));
              ExitFullScreen();
              break;
            case ZOOM_PASTE:
              AppletPaste(zoom_slot);
              ExitFullScreen();
              break;
            case ZOOM_PICK_APPLET:
              if (zoom_slot == select_mode) {
                SetApplet(HEM_SIDE(zoom_slot), next_applet[zoom_slot]);
                ExitFullScreen();
              } else
                select_mode = zoom_slot;
              break;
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

        if (select_mode == h) {
            select_mode = -1; // Pushing a button for the selected side turns off select mode
        } else if (!clock_setup) {
            // regular applets get button release
            int index = my_applet[h];
            HS::get_applet(index, h)->OnButtonPress();
        }
    }

    // returns true if combo detected and release should be ignored
    bool CheckButtonCombos(const UI::Event &event) {
      if (event.mask == (OC::CONTROL_BUTTON_A | OC::CONTROL_BUTTON_B)) {
        ExitFullScreen();
        preset_cursor = 0;
        HS::popup_tick = 0;
        clock_setup = true;
        return true;
      }

      // B + left encoder: Save Preset
      if (event.mask == (OC::CONTROL_BUTTON_B | OC::CONTROL_BUTTON_L)) {
        clock_setup = false;
        ShowPresetSelector(SAVE_PRESET);
        return true;
      }

      // B + right encoder: Global Configuration
      if (event.mask == (OC::CONTROL_BUTTON_B | OC::CONTROL_BUTTON_R)) {
        clock_setup = false;
        ToggleConfigMenu();
        return true;
      }

      return false;
    }

    void DelegateSelectButtonPush(const UI::Event &event) {
      if (event.type == UI::EVENT_BUTTON_DOWN) return;

      const HEM_SIDE hemisphere = (event.control == OC::CONTROL_BUTTON_A)
                             ? LEFT_HEMISPHERE : RIGHT_HEMISPHERE;

      if (preset_cursor || view_state == CONFIG_MENU) {
        preset_cursor = 0;
        HS::popup_tick = 0;
        ExitFullScreen();
        first_click = -1;
        return;
      }

      if (clock_setup) {
        clock_setup = false;
        first_click = -1;
        return;
      }

      // Long hold and release for fullscreen
      if (event.type == UI::EVENT_BUTTON_LONG_RELEASE) {
        if (view_state == APPLET_FULLSCREEN && zoom_slot == hemisphere)
          ExitFullScreen();
        else
          SetFullScreen(hemisphere);

        first_click = -1;
        return;
      }

      HemisphereApplet* applet =
        HS::get_applet(my_applet[hemisphere], HEM_SIDE(hemisphere));

      // Select button becomes AUX while editing a visible applet
      if ((view_state == APPLETS ||
          (view_state == APPLET_FULLSCREEN && zoom_slot == hemisphere))
          && applet->EditMode()) {
        applet->AuxButton();
        first_click = -1;
        return;
      }

      // Double-click for applet configuration
      if (first_click == hemisphere &&
          HS::get_tick() - click_tick < HEMISPHERE_DOUBLE_CLICK_TIME) {
        SetAppletConfig(hemisphere);
        first_click = -1;
        return;
      }

      click_tick = HS::get_tick();
      first_click = hemisphere;

      if (view_state == APPLET_CONFIG) {
        if (zoom_slot != hemisphere)
          SetAppletConfig(hemisphere);
        else
          ExitFullScreen();
      } else if (view_state == APPLET_FULLSCREEN) {
        if (zoom_slot != hemisphere)
          SetFullScreen(hemisphere);
        else
          ExitFullScreen();
      } else {
        // Original Hemisphere applet selection
        select_mode = (select_mode == hemisphere) ? -1 : hemisphere;
      }
    }

    void DelegateEncoderMovement(const UI::Event &event) {
        const HEM_SIDE h = (event.control == OC::CONTROL_ENCODER_L) ? LEFT_HEMISPHERE : RIGHT_HEMISPHERE;
        const int increment = event.value;

        if (HS::q_edit) {
          HS::QEditEncoderMove(h, increment);
          return;
        }
        if (HS::midi_edit) {
          HS::MEditEncoderMove(h, increment);
          return;
        }

        if (view_state == CONFIG_MENU) {
          ConfigEncoderAction(h, increment);
          return;
        }

        if (clock_setup) {
          if (h == LEFT_HEMISPHERE)
            ClockSetup_instance.OnLeftEncoderMove(increment);
          else
            ClockSetup_instance.OnEncoderMove(increment);

          return;
        }

        if (view_state == APPLET_FULLSCREEN) {
          HS::get_applet(my_applet[zoom_slot], HEM_SIDE(zoom_slot))->OnEncoderMove(increment);
        } else if (view_state == APPLET_CONFIG) {
            if (select_mode == zoom_slot)
              ChangeApplet(HEM_SIDE(zoom_slot), increment);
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
        } else if (select_mode == h) {
          // old style select mode
          ChangeApplet(h, increment);
          SetApplet(h, next_applet[h]);
        } else {
            int index = my_applet[h];
            HS::get_applet(index, h)->OnEncoderMove(increment);
        }
    }

    void ToggleConfigMenu() {
      if (view_state == CONFIG_MENU) {
        preset_cursor = 0;
        HS::popup_tick = 0;
        ExitFullScreen();
      } else {
        ExitFullScreen();
        view_state = CONFIG_MENU;
      }
    }

    void ShowPresetSelector(int cursor = LOAD_PRESET) {
      ExitFullScreen();
      view_state = CONFIG_MENU;
      config_page = LOADSAVE_POPUP;
      config_cursor = cursor;
      preset_cursor = constrain(preset_id + 1, 1, HEM_NR_OF_PRESETS);
    }

    void ExitFullScreen() {
      if (select_mode > -1)
        next_applet[select_mode] = my_applet[select_mode];

      view_state = APPLETS;
      zoom_slot = -1;
      isEditing = false;
      ClearEditInputMap();
      select_mode = -1;
    }

    void SetFullScreen(int hemisphere) {
      ExitFullScreen();
      zoom_slot = hemisphere;
      view_state = APPLET_FULLSCREEN;
    }

    void SetAppletConfig(int hemisphere) {
      ExitFullScreen();
      zoom_slot = hemisphere;
      next_applet[hemisphere] = my_applet[hemisphere];
      view_state = APPLET_CONFIG;
    }


private:
    int preset_id = -1;
    int queued_preset = -1;
    int preset_cursor = 0;
    int my_applet[2]; // Indexes to applets
    int next_applet[2]; // queued from UI thread, handled by Controller
    uint64_t clock_data, global_data, applet_data[2]; // cache of applet data
    bool clock_setup;
    int config_cursor = 0;
    int config_page = 0;
    int dummy_count = 0;

    int select_mode = -1;
    int zoom_slot; // Which of the hemispheres (if any) is in fullscreen/help mode, -1 if none
    int zoom_cursor;
    int copy_src = -1;

    enum HemZoomCursor {
      ZOOM_RESET, ZOOM_COPY, ZOOM_PASTE,
      ZOOM_PICK_APPLET,
      ZOOM_TRIG1, ZOOM_TRIG2,
      ZOOM_CV1, ZOOM_CV2,
      ZOOM_OUT1, ZOOM_OUT2,

      ZOOM_COUNT
    };


    uint32_t click_tick; // Measure time between clicks for double-click
    int first_click; // The first button pushed of a double-click set, to see if the same one is pressed

    // State machine
    enum HEMView {
      APPLETS,
      APPLET_FULLSCREEN,
      APPLET_CONFIG,
      CONFIG_MENU,
      PRESET_PICKER,
      CLOCK_SETUP,
    };
    HEMView view_state = APPLETS;

    enum HEMConfigCursor {
        DELETE_PRESET,
        LOAD_PRESET, SAVE_PRESET,
        AUTO_SAVE,
        RANDOMIZER, // past this point goes full screen

        // General Settings
        TRIG_LENGTH,
        SCREENSAVER_MODE,
        CURSOR_MODE,
        PRESET_JUMP_TRIG,
        MIDI_BEND_RANGE,
        MIDI_PC_CHANNEL,
        AUTO_MIDI,
        MIDI_POLY_MODE,
        // MIDI_THRU_TOGGLE,

        // Input Remapping
        TRIGMAP1, TRIGMAP2, TRIGMAP3, TRIGMAP4,
        CVMAP1, CVMAP2, CVMAP3, CVMAP4,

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

        // Applet visibility (dummy position)
        SHOWHIDELIST,

        MAX_CURSOR = MIDIMAP32
    };

    enum HEMConfigPage {
      LOADSAVE_POPUP,
      CONFIG_SETTINGS,
      INPUT_SETTINGS,
      QUANTIZER_SETTINGS,
      MIDI_MAPS,
      SHOWHIDE_APPLETS,

      LAST_PAGE = SHOWHIDE_APPLETS
    };

    void ConfigEncoderAction(const int h, const int dir) {
        if (!isEditing && !preset_cursor) {
          if (h == 0) { // change pages
            config_page = constrain(config_page + dir, 0, LAST_PAGE);

            const int cursorpos[] = { LOAD_PRESET, TRIG_LENGTH, TRIGMAP1, QUANT1, MIDIMAP1, SHOWHIDELIST };
            config_cursor = cursorpos[config_page];
          } else if (config_page == SHOWHIDE_APPLETS) {
            showhide_cursor.Scroll(dir);
          } else { // move cursor
            config_cursor = constrain(config_cursor + dir, LOAD_PRESET, MAX_CURSOR);

            if (config_cursor <= RANDOMIZER) config_page = LOADSAVE_POPUP;
            else if (config_cursor < TRIGMAP1) config_page = CONFIG_SETTINGS;
            else if (config_cursor < QUANT1) config_page = INPUT_SETTINGS;
            else if (config_cursor < MIDIMAP1) config_page = QUANTIZER_SETTINGS;
            else if (config_cursor < SHOWHIDELIST) config_page = MIDI_MAPS;
            //else config_page = SHOWHIDE_APPLETS;

            ResetCursor();
          }
          if (config_cursor > RANDOMIZER) HS::popup_tick = 0;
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
              preset_cursor = constrain(preset_cursor + dir, 1, HEM_NR_OF_PRESETS);
            }
            break;
        }
    }
    void DeletePreset(int id) {
      uint16_t preset_key = id << 9;
      // non-global values are all 0-99 in the enum
      for (int i = 0; i < 100; ++i) {
        PhzConfig::deleteKey(preset_key | i);
      }
    }
    void ConfigButtonPush(int h) {
        if (preset_cursor) {
          // Save or Load on button push
          switch (config_cursor) {
            case DELETE_PRESET:
              DeletePreset(preset_cursor - 1);
              break;
            case SAVE_PRESET:
              StoreToPreset(preset_cursor - 1);
              break;
            case LOAD_PRESET:
              QueuePresetLoad(preset_cursor - 1);
              break;
          }

          preset_cursor = 0; // deactivate preset selection
          view_state = APPLETS;
          isEditing = false;
          return;
        }

        switch (config_cursor) {
        case RANDOMIZER:
            ++dummy_count;
            // reset input mappings to defaults
            HS::ResetMappings();
            // randomize both applets
            for (int ch = 0; ch < 2; ++ch) {
              SetApplet(HEM_SIDE(ch), random(HEMISPHERE_AVAILABLE_APPLETS));
            }
            break;

        case DELETE_PRESET:
        case SAVE_PRESET:
        case LOAD_PRESET:
            preset_cursor = preset_id + 1;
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
          if (CheckEditInputMapPress(
                config_cursor,
                IndexedInput(CVMAP1, cvmap[0]),
                IndexedInput(CVMAP2, cvmap[1]),
                IndexedInput(CVMAP3, cvmap[2]),
                IndexedInput(CVMAP4, cvmap[3])
              ))
            break;
        case TRIGMAP1:
        case TRIGMAP2:
        case TRIGMAP3:
        case TRIGMAP4:
            if (CheckEditInputMapPress(
                  config_cursor,
                  IndexedInput(TRIGMAP1, trigmap[0]),
                  IndexedInput(TRIGMAP2, trigmap[1]),
                  IndexedInput(TRIGMAP3, trigmap[2]),
                  IndexedInput(TRIGMAP4, trigmap[3])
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

            /*
        case MIDI_THRU_TOGGLE:
            HS::midi_thru_enabled = !HS::midi_thru_enabled;
            break;
            */

        case SHOWHIDELIST:
            if (h == 0) // left encoder inverts selection
            {
              HS::hidden_applets[0] = ~HS::hidden_applets[0];
              HS::hidden_applets[1] = ~HS::hidden_applets[1];
            }
            else // right encoder toggles current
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

    void DrawInputMappings() const {
        gfxHeader("<  Input Mapping  >");
        gfxIcon(25, 19, TR_ICON);
        gfxIcon(89, 19, TR_ICON);
        gfxIcon(25, 39, CV_ICON);
        gfxIcon(89, 39, CV_ICON);

        for (int ch=0; ch<4; ++ch) {
          // Physical trigger input mappings
          gfxPrint(4 + ch*32, 25, HS::trigmap[ch].InputName() );

          // Physical CV input mappings
          gfxPrint(4 + ch*32, 45, HS::cvmap[ch].InputName() );
        }

        gfxLine(64, 11, 64, 63);

        switch (config_cursor) {
        case TRIGMAP1:
        case TRIGMAP2:
        case TRIGMAP3:
        case TRIGMAP4:
          gfxCursor(4 + 32*(config_cursor - TRIGMAP1), 33, 19);
          break;
        case CVMAP1:
        case CVMAP2:
        case CVMAP3:
        case CVMAP4:
          gfxCursor(4 + 32*(config_cursor - CVMAP1), 53, 19);
          break;
        }

        gfxDisplayInputMapEditor();
    }

    void DrawQuantizerConfig() const {
        gfxHeader("< Quantizer Setup >");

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

    void DrawConfigMenu() const {
        // --- Config Selection
        gfxHeader("< General Settings >");

        const int NUM_ROWS = TRIGMAP1 - TRIG_LENGTH; // lol weird
        const int SHOW_ROWS = 6;
        const int ROW_HEIGHT = 8;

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
      return PhzConfig::getValue(id << 9 | APPLET_METADATA_KEY, data);
    }

    const uint8_t* GetAppletIcon(int id, size_t h) const {
      uint64_t data = 0;
      PhzConfig::getValue(id << 9 | APPLET_METADATA_KEY, data);
      int idx = HS::get_applet_index_by_id( Unpack(data, PackLocation{h*8, 8}) );
      return HS::get_applet_icon(idx);
    }
    const char* GetAppletName(int id, size_t h) const {
      uint64_t data = 0;
      PhzConfig::getValue(id << 11 | APPLET_METADATA_KEY, data);
      int idx = HS::get_applet_index_by_id( Unpack(data, PackLocation{h*8, 8}) );
      return HS::get_applet_name(idx);
    }
    void DrawPresetSelector() const {
        const char * const hdrtxt[] = { "DEL!", "Load", "Save", "???" };
        gfxHeader(hdrtxt[config_cursor]);
        gfxPrint(30, 1, "Preset");
        gfxDottedLine(16, 11, 16, 63);

        int y = 5 + constrain(preset_cursor,1,5)*10;
        gfxIcon(0, y, RIGHT_ICON);
        const int top = constrain(preset_cursor - 4, 1, HEM_NR_OF_PRESETS) - 1;
        y = 15;
        for (int i = top; i < HEM_NR_OF_PRESETS && i < top + 5; ++i)
        {
            if (i == preset_id)
              gfxIcon(8, y, ZAP_ICON);
            else
              gfxPrint(8, y, OC::Strings::capital_letters[i]);

            if (!isValidPreset(i))
                gfxPrint(18, y, "(empty)");
            else {
                gfxIcon(18, y, GetAppletIcon(i, 0));
                gfxPrint(26, y, GetAppletName(i, 0));
                gfxPrint(", ");
                gfxPrint(GetAppletName(i, 1));
                gfxIcon(120, y, GetAppletIcon(i, 1), true);
            }

            y += 10;
        }
    }

};

void ReceiveManagerSysEx() {
    // TODO: reimplement SysEx backup
    //if (hem_active_preset) hem_active_preset->OnReceiveSysEx();
}

////////////////////////////////////////////////////////////////////////////////
//// O_C App Functions
////////////////////////////////////////////////////////////////////////////////

// App stubs
void AppHemisphere::Init() {
  BaseStart();
}

size_t AppHemisphere::SaveAppData(util::StreamBufferWriter &stream_buffer) const {
  return 0;
}
size_t AppHemisphere::RestoreAppData(util::StreamBufferReader &stream_buffer) {
  return 0;
}

void AppHemisphere::Process(OC::IOFrame *ioframe) {
  BaseController(ioframe);
}
void AppHemisphere::GetIOConfig(OC::IOConfig &ioconfig) const
{
  using namespace OC;
  ioconfig.digital_inputs[DIGITAL_INPUT_1].set("TR1");
  ioconfig.digital_inputs[DIGITAL_INPUT_2].set("TR2");
  ioconfig.digital_inputs[DIGITAL_INPUT_3].set("TR3");
  ioconfig.digital_inputs[DIGITAL_INPUT_4].set("TR4");

  ioconfig.cv[0].set("C 1");
  ioconfig.cv[1].set("C 2");
  ioconfig.cv[2].set("C 3");
  ioconfig.cv[3].set("C 4");

  ioconfig.outputs[0].set("Left A", OUTPUT_MODE_PITCH);
  ioconfig.outputs[1].set("Left B", OUTPUT_MODE_PITCH);
  ioconfig.outputs[2].set("Right C", OUTPUT_MODE_PITCH);
  ioconfig.outputs[3].set("Right D", OUTPUT_MODE_PITCH);
}

void AppHemisphere::HandleAppEvent(OC::AppEvent event) {
    switch (event) {
    case OC::APP_EVENT_RESUME:
        Resume();
        break;

    case OC::APP_EVENT_SCREENSAVER_ON:
    case OC::APP_EVENT_SUSPEND:
        Suspend();
        break;

    default: break;
    }
}

void AppHemisphere::Loop() {
}

void AppHemisphere::DrawMenu() const {
    View();
}

void AppHemisphere::DrawScreensaver() const {
    switch (HS::screensaver_mode) {
    case SCREEN_ZIPS:
    case SCREEN_STARS:
    case SCREEN_ZAPS:
        ZapScreensaver(screensaver_mode - SCREEN_ZAPS);
        break;
    case SCREEN_SCOPE:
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
void AppHemisphere::DrawDebugInfo() const {
  // TODO:
}

void AppHemisphere::HandleButtonEvent(const UI::Event &event) {
    switch (event.type) {
      case UI::EVENT_MISC:
        if (event.control == UI::MISC_PRESET_LOAD) QueuePresetLoad(event.value);
        if (event.control == UI::MISC_PRESET_SAVE) StoreToPreset(event.value);
        break;

      case UI::EVENT_BUTTON_DOWN:
        if (event.control == OC::CONTROL_BUTTON_M) {
            ToggleClockRun();
            OC::ui.SetButtonIgnoreMask(); // ignore release and long-press
            break;
        }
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

          OC::ui.SetButtonIgnoreMask();
          break;
        }

        if (HS::midi_edit) {
          if (event.control == OC::CONTROL_BUTTON_A) {
            mview = constrain(mview - 1, 0, MIDIMAP_MAX-1);
            config_cursor = MIDIMAP1 + mview;
          } else if (event.control == OC::CONTROL_BUTTON_B) {
            mview = constrain(mview + 1, 0, MIDIMAP_MAX-1);
            config_cursor = MIDIMAP1 + mview;
          } else {
            // TODO: auto-learn from Z button
            HS::midi_edit = 0;
            HS::popup_tick = 0;
            select_mode = -1;
          }
          OC::ui.SetButtonIgnoreMask();
          break;
        }

        if (CheckButtonCombos(event)) {
          click_tick = 0;
          first_click = -1;
          OC::ui.SetButtonIgnoreMask(event.mask);
          break;
        }

        // most button-down events fall through here
      case UI::EVENT_BUTTON_PRESS:
        if (event.control == OC::CONTROL_BUTTON_A || event.control == OC::CONTROL_BUTTON_B) {
            DelegateSelectButtonPush(event);
        } else if (event.control == OC::CONTROL_BUTTON_L || event.control == OC::CONTROL_BUTTON_R) {
            DelegateEncoderPush(event);
        }

        break;

      case UI::EVENT_BUTTON_LONG_PRESS:
        break;

      case UI::EVENT_BUTTON_LONG_RELEASE:
            if (event.control == OC::CONTROL_BUTTON_A ||
                event.control == OC::CONTROL_BUTTON_B) {
              DelegateSelectButtonPush(event);
              break;
            }
            if (event.control == OC::CONTROL_BUTTON_L) ToggleClockRun();
            if (event.control == OC::CONTROL_BUTTON_R) OC::ui.JumpToMenu();
            break;

      default: break;
    }
}

void AppHemisphere::HandleEncoderEvent(const UI::Event &event) {
    DelegateEncoderMovement(event);
}
