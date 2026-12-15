// Copyright (c) 2015, 2016 Max Stadler, Patrick Dowling
//
// Original Author : Max Stadler
// Heavily modified: Patrick Dowling (pld@gurkenkiste.com)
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

// Main startup/loop for O&C firmware

#include <Arduino.h>
#include <EEPROM.h>

#include "OC_core.h"
#include "OC_app_switcher.h"
#include "OC_apps.h"
#include "OC_DAC.h"
#include "OC_debug.h"
#include "OC_gpio.h"
#include "OC_global_settings.h"
#include "OC_ADC.h"
#include "OC_calibration.h"
#include "OC_digital_inputs.h"
#include "OC_menus.h"
#include "OC_strings.h"
#include "OC_ui.h"
#include "OC_options.h"
#include "src/drivers/display.h"
#include "src/drivers/ADC/OC_util_ADC.h"
#include "util/util_debugpins.h"
#include "VBiasManager.h"
#include "HSMIDI.h"
#include "HSIOFrame.h"

#include "PhzConfig.h"
#include "PresetEngine.h"
#include "PresetBus.h"
#include "PresetBusUI.h"

#if defined(ARDUINO_TEENSY41)
USBHost thisUSB;
USBHub hub1(thisUSB);
MIDIDevice_BigBuffer usbHostMIDI[2] {
  MIDIDevice_BigBuffer(thisUSB),
  MIDIDevice_BigBuffer(thisUSB)
};
#ifdef USB_GAMEPAD
USBHIDParser hid1(thisUSB);
JoystickController joystick(thisUSB);
#endif
MIDI_CREATE_CUSTOM_INSTANCE(HardwareSerial, Serial8, MIDI1, MyMidiSettings);
#include "AudioIO.h"
#include "usb_desc.h"
#include "Wire.h"
#ifdef MULTIBOOT
#include "util/cachedisable.h"
#endif

FLASHMEM __attribute__((noinline)) 
void ScanI2C() {
  noInterrupts();

  Serial.println("...Scanning i2c addresses...");
  uint8_t error;
  for (uint8_t address = 1; address < 127; address++) {
    // The i2c_scanner uses the return value of
    // the Write.endTransmisstion to see if
    // a device did acknowledge to the address.
    Wire.beginTransmission(address);
    error = Wire.endTransmission();

    if (error == 0) {
      Serial.print("I2C device found at address 0x");
      if (address < 16) Serial.print("0");
      Serial.println(address, HEX);
    } else if (error == 4) {
      Serial.print("Unknown error at address 0x");
      if (address < 16) Serial.print("0");
      Serial.println(address, HEX);
    } //else { Serial.print("Nothing happened at address 0x"); }
  }

  interrupts();
}

void handleUSBSysEx(const uint8_t *data, uint16_t size, bool last) {
  // pass thru to TRS directly
  Serial8.write(data, size);
}

#endif // ARDUINO_TEENSY41

uint_fast8_t MENU_REDRAW = true;
volatile uint32_t loop_counter = 0; // loop rate for the preset bus stats
static OC::UiMode ui_mode = OC::UI_MODE_MENU;
static DMAMEM OC::IOFrame io_frames[IO_BUFFER_SIZE];

/*  ------------------------ UI timer ISR ---------------------------   */

IntervalTimer UI_timer;

void FASTRUN UI_timer_ISR() {
  OC_DEBUG_PROFILE_SCOPE(OC::DEBUG::UI_cycles);
  OC::ui.Poll();

  const size_t evq = OC::ui.get_queue_size();
  OC::DEBUG::UI_queue_max = max(OC::DEBUG::UI_queue_max, evq);

  OC_DEBUG_RESET_CYCLES(OC::ui.ticks(), 2048, OC::DEBUG::UI_cycles);
}

/*  ------------------------ core timer ISR ---------------------------   */
IntervalTimer CORE_timer;
volatile bool OC::CORE::app_isr_enabled = false;
volatile bool OC::CORE::display_update_enabled = false;
volatile bool OC::CORE::app_loop_enabled = false;
volatile uint32_t OC::CORE::ticks = 0;

void FASTRUN CORE_timer_ISR() {
  DEBUG_PIN_SCOPE(OC_GPIO_DEBUG_PIN2);
  OC_DEBUG_PROFILE_SCOPE(OC::DEBUG::ISR_cycles);

  using namespace OC;

  // DAC and display share SPI. By first updating the DAC values, then starting
  // a DMA transfer to the display things are fairly nicely interleaved. In the
  // next ISR, the display transfer is finalized (CS update).

  display::Flush();
  DAC::Update();
  display::Update();

  // see OC_ADC.h for details; empirically (with current parameters), Scan_DMA() picks up new samples @ 5.55kHz
  OC::ADC::Scan_DMA();

  // cap it at half (64 ticks, 3.6ms)
  const size_t qsize = CORE::get_queue_size();
  if (qsize < IO_BUFFER_SIZE / 2) {
    // Pin changes are tracked in separate ISRs, so depending on prio it might
    // need extra precautions. Note: This call is required to clear flags
    DigitalInputs::Scan();

    ++CORE::ticks;
    if (CORE::app_isr_enabled) {
      const uint32_t msk = IO_BUFFER_SIZE - 1; // same as modulo for pow2
      const size_t l_frame = CORE::ticks & msk;

      // -- load the current frame, +1 to the queue
      OC::app_switcher.LoadFrame(&io_frames[l_frame]);

      CORE::queue_max = max(CORE::queue_max, qsize + 1);
      CONSTRAIN(CORE::queue_max, 1, IO_BUFFER_SIZE-2);

      size_t s_frame = (CORE::ticks - CORE::queue_max - 1) & msk;
      // we can catch back up to realtime if the frame outputs haven't changed
      if (qsize + 1 < CORE::queue_max
        && (io_frames[s_frame] == io_frames[(s_frame - 1) & msk])) {
        static int throttle = 0;
        if (++throttle > 16) {
          throttle = 0;
          --CORE::queue_max;
          s_frame = (s_frame + 1) & msk;
        }
      }
      // -- send the latest (changed) frame that has been processed
      // Dynamic latency based on measured "high water mark" of the CORE event queue
      // This is normally very low unless/until the Audio ISR takes more time.
      // With audio block size = 128 samples, at 48kHz, this should max out at ~2.7ms
      // or 45 CORE ticks before things fall apart.
      OC::app_switcher.SendFrame(&io_frames[s_frame]);
    }
  } else // queue is full
    ++DEBUG::core_queue_overflow;

  OC_DEBUG_RESET_CYCLES(OC::CORE::ticks, 16384, OC::DEBUG::ISR_cycles);
}

void OC::CORE::Process(const uint16_t tick) {
  if (app_isr_enabled) {
    OC::app_switcher.Process(&io_frames[tick & (IO_BUFFER_SIZE-1)]);
  }
}

/*       ---------------------------------------------------------         */

#ifdef MULTIBOOT
extern "C" {
  static void jump_to_alt(uint32_t choice) {
    const uint32_t JUMP_ADDR = 0x60000000 + (choice * 0x100000);
    uint32_t instptr = JUMP_ADDR + 0x1000 + sizeof(uint32_t);
    uint32_t instaddr = *(uint32_t*)instptr;
    ((void (*)(void))instaddr)();
  }
}

// boot-time only; noinline so FLASHMEM sticks (free-function LTO rule)
FLASHMEM __attribute__((noinline)) void BootMenu(const bool show) {
  bool save = false;
  int choice = -1;

  while (show) {
    const bool z_held = OC::ui.read_immediate(OC::CONTROL_BUTTON_Z);
    const bool a_held = OC::ui.read_immediate(OC::CONTROL_BUTTON_A);
    const bool b_held = OC::ui.read_immediate(OC::CONTROL_BUTTON_B);
    const bool x_held = OC::ui.read_immediate(OC::CONTROL_BUTTON_X);
    const bool y_held = OC::ui.read_immediate(OC::CONTROL_BUTTON_Y);
    const bool any_held = (a_held || b_held || z_held || x_held || y_held);

    if (a_held) choice = 0;
    if (b_held) choice = 1;
    if (x_held) choice = 2;
    if (y_held) choice = 3;
    if (choice > -1) {
      if (OC::calibration_data.bootchoice() != (uint32_t)choice) {
        OC::calibration_data.set_bootchoice(choice);
        if (z_held) {
          save = true;
        }
      }
      if (!any_held)
        break;
    }

    GRAPHICS_BEGIN_FRAME(true);
    graphics.setPrintPos(1, 5);
    graphics.print("USB Device Mode:");

    graphics.setPrintPos(1, 15);
    graphics.print("A: MIDI + Audio");
    if (any_held && 0 == OC::calibration_data.bootchoice()) {
      graphics.invertRect(1, 15, 127, 9);
    }
    graphics.setPrintPos(1, 25);
    graphics.print("B: MIDI");
    if (any_held && 1 == OC::calibration_data.bootchoice()) {
      graphics.invertRect(1, 25, 127, 9);
    }
    graphics.setPrintPos(1, 35);
    graphics.print("X: MTP + O_C Stock");
    if (any_held && 2 == OC::calibration_data.bootchoice()) {
      graphics.invertRect(1, 35, 127, 9);
    }
    graphics.setPrintPos(1, 45);
    graphics.print("Y: (HW Debug)");
    if (any_held && 3 == OC::calibration_data.bootchoice()) {
      graphics.invertRect(1, 45, 127, 9);
    }

    graphics.setPrintPos(1, 55);
    graphics.print("(hold Z to set)");
    GRAPHICS_END_FRAME();

    OC::CORE::FlushTasks();

    delay(1);
  }

  if (save) {
    OC::calibration_save();
  }

  // check choice and jump
  if (OC::calibration_data.bootchoice() == 3) {
    for (int i = 0; i < DAC_CHANNEL_COUNT; ++i) {
      // -3V to +4V
      OC::DAC::set_octave(DAC_CHANNEL(i), i-3);
    }
    OC::ui.DebugStats();
  } else if (OC::calibration_data.bootchoice() != MULTIBOOT) {
    GRAPHICS_BEGIN_FRAME(true);
    graphics.setPrintPos(1, 28);
    graphics.print("Switching to alt mode!");
    GRAPHICS_END_FRAME();
    AudioNoInterrupts();
    delay(10);
    disableCache();
    jump_to_alt(OC::calibration_data.bootchoice());
  }
}
#endif

#if defined(__IMXRT1062__)
// fill DMAMEM with zeroes to be safe
extern unsigned long _heap_start;
extern "C" FLASHMEM void startup_middle_hook(void) {
  memset((void *)0x20200000, 0, (uint32_t)&_heap_start - 0x20200000u);
}


// ---------------------------------------------------------------------------
// Crash forensics + hardware watchdog (T4.x)
// ---------------------------------------------------------------------------

// temp buffer to capture CrashReport text at boot
static DMAMEM char crash_buf[1024];
class BufferPrint : public Print {
public:
  char *buf = crash_buf;
  size_t len = 0;
  size_t write(uint8_t c) override {
    if (len < sizeof(crash_buf) - 1) { buf[len++] = c; buf[len] = 0; return 1; }
    return 0;
  }
};
static BufferPrint crash_capture;

// Reset cause, captured then cleared at boot: SRSR bits are sticky w1c and
// would otherwise show every cause since the last power-on, forever.
static uint32_t boot_srsr = 0;

// WDOG1: 128s timeout, fed only from loop().
// a hard loop() hang reboots instead of bricking the module until power-cycle.
static bool watchdog_armed = false;
FLASHMEM static void watchdog_arm() {
  CCM_CCGR3 |= CCM_CCGR3_WDOG1(CCM_CCGR_ON);
  asm volatile("dsb");
  WDOG1_WMCR = 0;
  WDOG1_WCR = (uint16_t)(255u << 8)  // WT: (255+1)*0.5s = 128s
            | WDOG_WCR_WDE | WDOG_WCR_SRS | WDOG_WCR_WDA
            | WDOG_WCR_WDBG | WDOG_WCR_WDZST;
  watchdog_armed = true;
}
void watchdog_feed() {  // also fed by long preset bus writes
  WDOG1_WSR = 0x5555;
  WDOG1_WSR = 0xAAAA;
}

// A full LittleFS format can exceed 128s worst-case (flash sector erase is
// 400ms MAX) - the one legitimate loop-blocking op longer than the
// watchdog. Feed from a timer for its duration only.
static IntervalTimer wdog_format_feeder;
static void watchdog_feed_isr() { watchdog_feed(); }  // ISR: stays in ITCM
FLASHMEM static void watchdog_feed_during(void (*op)()) {
  wdog_format_feeder.begin(watchdog_feed_isr, 1000000);  // 1s
  op();
  wdog_format_feeder.end();
}
#endif

FLASHMEM void setup() {
  delay(50);
#if defined(__IMXRT1062__)
  boot_srsr = SRC_SRSR;
  SRC_SRSR = boot_srsr;  // w1c: next boot reports only its own cause
#endif
  Serial.begin(9600);

  if (CrashReport) {
    // stash the report so it can be appended to CRASH.LOG once the filesystem is up
    crash_capture.print(CrashReport);
    while (!Serial && millis() < 3000) ; // wait
    Serial.println(crash_capture.buf);
    delay(1500);
  }

  #if defined(ARDUINO_TEENSY41)
  OC::Pinout_Detect();
  #endif
#if defined(__MK20DX256__)
  NVIC_SET_PRIORITY(IRQ_PORTB, 0); // TR1 = 0 = PTB16
#endif
  SPI_init();
  SERIAL_PRINTLN("* O&C BOOTING...");
  SERIAL_PRINTLN("* %s", OC::Strings::VERSION);

  OC::DEBUG::Init();
  OC::DigitalInputs::Init();

#if defined(__IMXRT1062__) && defined(ARDUINO_TEENSY41)
  if (DAC8568_Uses_SPI) {
    // DAC8568 Vref does not turn on by default like DAC8565
    // best to turn on Vref as early as possible for analog
    // circuitry to settle
    OC::DAC::DAC8568_Vref_enable();
  }
  if (ADC33131D_Uses_FlexIO) {
    // ADC33131D wants calibration for Vref, takes ~1150 ms
    OC::ADC::ADC33131D_Vref_calibrate();
  } else {
#endif
    delay(400);
#if defined(__IMXRT1062__) && defined(ARDUINO_TEENSY41)
  }
#endif

  OC::calibration_load();
  OC::SetFlipMode(OC::calibration_data.flipcontrols());

#if defined(ARDUINO_TEENSY41)
  Wire.begin();
  Wire.setClock(100000);
#endif

  OC::ADC::Init(&OC::calibration_data.adc, OC::calibration_data.flipcontrols());
  OC::ADC::Init_DMA();
  OC::DAC::Init(&OC::calibration_data.dac, &OC::global_settings.autotune_calibration_data, OC::calibration_data.flipcontrols());

  display::AdjustOffset(OC::calibration_data.display_offset);
  display::SetFlipMode( OC::calibration_data.flipscreen() );
  display::Init();

  GRAPHICS_BEGIN_FRAME(true);
  GRAPHICS_END_FRAME();

  OC::ui.Init();
  OC::ui.configure_encoders(OC::calibration_data.encoder_config());

  SERIAL_PRINTLN("* CORE ISR @%luus", OC_CORE_TIMER_RATE);
  for (auto &io_frame : io_frames) io_frame.Reset();
  CORE_timer.begin(CORE_timer_ISR, OC_CORE_TIMER_RATE);
  CORE_timer.priority(OC_CORE_TIMER_PRIO);

  // Wait until there's at least some ADC values read
  delay(4);
  uint32_t random_seed =
      OC::ADC::raw_value(ADC_CHANNEL_1) * OC::ADC::raw_value(ADC_CHANNEL_2) +
      OC::ADC::raw_value(ADC_CHANNEL_3) + OC::ADC::raw_value(ADC_CHANNEL_4);
  randomSeed(random_seed);

  SERIAL_PRINTLN("* UI ISR @%luus", OC_UI_TIMER_RATE);
  UI_timer.begin(UI_timer_ISR, OC_UI_TIMER_RATE);
  UI_timer.priority(OC_UI_TIMER_PRIO);

  // first sign of life
  GRAPHICS_BEGIN_FRAME(true);
  graphics.setPrintPos(1, 28);
  graphics.print("*Main Screen Turn On*");
  GRAPHICS_END_FRAME();

#if defined(ARDUINO_TEENSY41)
  // Standard MIDI I/O on Serial8, only for Teensy 4.1
  if (MIDI_Uses_Serial8) {
    static uint8_t txbuf[512] = {0};
    static uint8_t rxbuf[512] = {0};
    Serial8.addMemoryForWrite(txbuf, sizeof(txbuf));
    Serial8.addMemoryForRead(rxbuf, sizeof(rxbuf));
    Serial8.begin(31250);
    MIDI1.begin(MIDI_CHANNEL_OMNI);
    usbMIDI.setHandleSysEx(handleUSBSysEx);
  }
  // USB Host support for 4.1 only
  thisUSB.begin();
#endif

#if defined(MULTIBOOT) && (MULTIBOOT == 0)
  delay(100);
  BootMenu(OC::ui.read_immediate(OC::CONTROL_BUTTON_Z));
#endif

  // --- more hardware init
#if defined(ARDUINO_TEENSY41)
  // this takes a couple seconds to timeout if no card
  SDcard_Ready = SD.begin(BUILTIN_SDCARD);

  if (I2S2_Audio_ADC && I2S2_Audio_DAC) {
    OC::AudioIO::Init();
  }
#endif

  // initialize LittleFS for config files
  PhzConfig::Init();

  // append any captured crash report to CRASH.LOG (rotate at 8KB)
  if (crash_capture.len) {
    File cl = PhzConfig::myfs.open("CRASH.LOG", FILE_READ);
    const bool rotate = cl && cl.size() > 8192;
    if (cl) cl.close();
    if (rotate) {  // keep one generation of history instead of deleting
      PhzConfig::myfs.remove("CRASH.OLD");
      PhzConfig::myfs.rename("CRASH.LOG", "CRASH.OLD");
    }
    cl = PhzConfig::myfs.open("CRASH.LOG", FILE_WRITE);  // append
    if (cl) {
      cl.printf("--- boot @ %lu ms ---\n", millis());
      cl.write((const uint8_t *)crash_capture.buf, crash_capture.len);
      cl.close();
      Serial.println("CrashReport appended to CRASH.LOG");
    }
  }

  // Display loading splash screen and optional calibration
  bool reset_settings = false;
  ui_mode = OC::ui.Splashscreen(reset_settings, 0);

  bool start_cal = false;
  if (ui_mode == OC::UI_MODE_CALIBRATE) {
    start_cal = true;
    ui_mode = OC::UI_MODE_MENU;
  }
  OC::ui.set_screensaver_timeout(OC::calibration_data.screensaver_timeout);

#ifdef VOR
  VBiasManager *vbias_m = vbias_m->get();
  vbias_m->SetState(VBiasManager::BI);
#endif

  bool firstrun = false;
  // load global config file. try SD first, fallback to LFS.
  // success indicates it is not our first time
  firstrun = !(PhzConfig::load_config(PhzConfig::CONFIG_FILENAME, SD) || PhzConfig::load_config());
  if (firstrun) {
    // GLOBALS.CFG missing/corrupt: try the boot-time backup before the
    // ConfirmReset flow gets a chance to threaten a factory wipe.
    if (PhzConfig::load_config(PhzConfig::BACKUP_FILENAME)) {
      Serial.println("CONFIG: GLOBALS.CFG bad; restored from GLOBALS.BAK");
      // re-materialize the primary from memory
      if (SDcard_Ready) PhzConfig::save_config(PhzConfig::CONFIG_FILENAME, SD);
      else PhzConfig::save_config();
      firstrun = false;
    }
  } else {
    // known-good primary: refresh the backup
    if (SDcard_Ready) PhzConfig::backup_config(SD);
    else PhzConfig::backup_config();
  }

  // initialize apps
  firstrun |= !OC::app_switcher.Init(reset_settings || firstrun);
#if defined(ARDUINO_TEENSY41) && defined(AUDIO_INTERFACE)
  // Force the audio output path into existence (lazy init).
  OC::AudioIO::OutputStream();
#endif

  OC::PresetEngine::Init();
  OC::PresetBus::Init();
  OC::PresetBusUI::Init();
  OC::PresetEngine::BootRecall();

  // Welcome splash
  OC::ui.Splashscreen(firstrun, 1);

  if (start_cal)
    OC::start_calibration();

  OC::app_switcher.current_app()->DispatchAppEvent(OC::APP_EVENT_RESUME);

#if defined(__IMXRT1062__)
  // loop takes over feeding from here
  watchdog_arm();
  SERIAL_PRINTLN("* WDOG1 armed (128s, fed from loop)");
#endif

  SERIAL_PRINTLN("[End of setup()]");
}

// Virtual button click or encoder detent
FLASHMEM __attribute__((noinline))
static void RemoteControl(int sel) {
  using namespace OC;
  switch (sel) {
    // short button press
    case 'a': ui.InjectButton(CONTROL_BUTTON_A); break;
    case 'b': ui.InjectButton(CONTROL_BUTTON_B); break;
    case 'x': ui.InjectButton(CONTROL_BUTTON_X); break;
    case 'y': ui.InjectButton(CONTROL_BUTTON_Y); break;
    case 'z': ui.InjectButton(CONTROL_BUTTON_Z); break;
    case 'l': ui.InjectButton(CONTROL_BUTTON_L); break;   // left encoder push
    case 'r': ui.InjectButton(CONTROL_BUTTON_R); break;   // right encoder push

    // COMBOS
    case '^': // A + B to go UP one screen
      ui.InjectButton(CONTROL_BUTTON_A, false, CONTROL_BUTTON_B);
      break;
    case 'v': // X + Y combo to go DOWN one screen
      ui.InjectButton(CONTROL_BUTTON_X, false, CONTROL_BUTTON_Y);
      break;
    case '<': // A + X to go LEFT one screen
      ui.InjectButton(CONTROL_BUTTON_A, false, CONTROL_BUTTON_X);
      break;
    case '>': // B + Y to go RIGHT one screen
      ui.InjectButton(CONTROL_BUTTON_B, false, CONTROL_BUTTON_Y);
      break;

    // lol backslash won't be problematic at all, right?
    case '\\': // A + Y diagonal
    case '|': // as an alternative
      ui.InjectButton(CONTROL_BUTTON_A, false, CONTROL_BUTTON_Y);
      break;
    case '/':  // B + X diagonal
      ui.InjectButton(CONTROL_BUTTON_B, false, CONTROL_BUTTON_X);
      break;
    case '_': // both encoders
      ui.InjectButton(CONTROL_BUTTON_L, false, CONTROL_BUTTON_R);
      break;

    // long-presses
    case 'A': ui.InjectButton(CONTROL_BUTTON_A, true); break;
    case 'B': ui.InjectButton(CONTROL_BUTTON_B, true); break;
    case 'X': ui.InjectButton(CONTROL_BUTTON_X, true); break;
    case 'Y': ui.InjectButton(CONTROL_BUTTON_Y, true); break;
    case 'Z': ui.InjectButton(CONTROL_BUTTON_Z, true); break;
    case 'L': ui.InjectButton(CONTROL_BUTTON_L, true); break;
    case 'R': ui.InjectButton(CONTROL_BUTTON_R, true); break;
    // encoder detent rotation
    case '(': ui.InjectEncoder(CONTROL_ENCODER_L, -1); break;
    case ')': ui.InjectEncoder(CONTROL_ENCODER_L,  1); break;
    case '[': ui.InjectEncoder(CONTROL_ENCODER_R, -1); break;
    case ']': ui.InjectEncoder(CONTROL_ENCODER_R,  1); break;
    default: break;
  }
}

static size_t cap_idx = 0;

FLASHMEM __attribute__((noinline))
void SerialHandler() {
  static bool unlocked = false;

  if (Serial && Serial.available() > 0) {
    bool capreq = !unlocked;
    uint8_t capscreen = 0xff;

    if (unlocked) do {
      static uint32_t cmd = 0;
      char c = Serial.read();
      cmd = (cmd << 8) | c;
      static uint8_t *cmd_bytes = (uint8_t*)&cmd;

      // handle full 4-byte commands - more destructive commands go here
      switch (cmd) {
        case FOURCCS("!weP"): // lock the door behind you if you want
          unlocked = false;
          continue;
        case FOURCCS("hey."):
          Serial.println(OC::Strings::greetings[random(OC::Strings::num_greetings)]);
          continue;
        case FOURCCS("F*ck"):
          Serial.println("!! ERASING ALL FILES on LittleFS !!");
          watchdog_feed_during([] { PhzConfig::eraseFiles(); });
          break;
        case FOURCCS("CLR!"):
          Serial.println("Resetting Config File!!");
          PhzConfig::clear_config();
          PhzConfig::save_config();
        default:
          break;
      }

      // upper byte of 2-byte commands
      switch (cmd_bytes[1]) {
        case '~': // inject button/encoder events
          RemoteControl(c);
          continue;

        case 'p': // preset load
          OC::ui.Inject(UI::EVENT_MISC, UI::MISC_PRESET_LOAD, c - 33, 0);
          continue;

        // 'PPn' == preset save
        case 'P':
          if (cmd_bytes[2] == 'P') {
            OC::ui.Inject(UI::EVENT_MISC, UI::MISC_PRESET_SAVE, c - 33, 0);
            continue;
          }

        default: break;
      }

      // handle 2-byte commands - requests for framebuffers, preset dumps, and other large payloads
      switch (cmd & 0xFFFF) {
        // specific framebuffer capture requests
        case TWOCCS("S0"):
        case TWOCCS("S1"):
        case TWOCCS("S2"):
        case TWOCCS("S3"):
          capscreen = c - '0';
        case TWOCCS("SS"): // single view mode
          capreq = true;
          continue;

        case TWOCCS("S?"): // which screen are we currently viewing?
          Serial.printf("%u\n", display::frame_buffer.get_screen_view());
          continue;

        // TODO: full array of applet names, current config data, etc.
      }

      // immediate one-character handlers - lightweight status requests/commands
      // XXX: take care to avoid overlap with longer commands...
      // if it overlaps, just make it a 2 or 4-char cmd instead
      switch (c) {
        case 'V': // Version
#if defined(ARDUINO_TEENSY41)
          Serial.println(OC::Strings::NAMES_VENDOR[OC::GetIDIndex()]);
#else
          Serial.println(OC::Strings::NAME);
#endif
          Serial.println(OC::Strings::RELEASE_NAME);
          Serial.printf("%s %s\n", OC::Strings::VERSION, OC::Strings::BUILD_TAG);
          break;
        case 'z':
          Serial.println("-=[ PEW PEW NERDS! ]=-");
          Serial.println("Secret Menu Options:");
          Serial.printf("'I' = Toggle App ISR [%s]\n", OC::CORE::app_isr_enabled ? "ON" : "OFF");
          Serial.printf("'D' = Toggle Display Redraw [%s]\n", OC::CORE::display_update_enabled ? "ON" : "OFF");
          Serial.printf("'L' = Toggle App Loop [%s]\n", OC::CORE::app_loop_enabled ? "ON" : "OFF");
#if defined(ARDUINO_TEENSY41)
          Serial.println("'N' = print Midi Log");
          Serial.println("'i' = scan all i2c addresses");
#endif
          Serial.println("'l' = list all files in flash (LittleFS)");
          Serial.println("'s' = list all files on SD card");
          Serial.println("'CLR!' = clear/reset default Config file");
          Serial.println("'F*ck' = format/erase all LittleFS files");
          Serial.println("'?' = print contents of CRASH.LOG");
          Serial.println("'~' + [abxyzlr<^>v] = simulate button");
          Serial.println("'p', slot + 33 = Preset Load");
          Serial.println("'P', slot + 33 = Preset Save");
#if defined(ARDUINO_TEENSY41)
          Serial.println("'b' = preset bus status");
          Serial.println("'v' = toggle preset bus logging");
#endif
          break;

        case 'I':
          OC::CORE::app_isr_enabled = !OC::CORE::app_isr_enabled;
          Serial.printf("App ISR = %s\n", OC::CORE::app_isr_enabled ? "ON" : "OFF");
          break;
        case 'D':
          OC::CORE::display_update_enabled = !OC::CORE::display_update_enabled;
          Serial.printf("Display Redraw = %s\n", OC::CORE::display_update_enabled ? "ON" : "OFF");
          break;
        case 'L':
          OC::CORE::app_loop_enabled = !OC::CORE::app_loop_enabled;
          Serial.printf("App Loop = %s\n", OC::CORE::app_loop_enabled ? "ON" : "OFF");
          break;

        case 'N':
          // MIDI monitor: dump the in/out event ring as one "N:..." line.
          MidiLog::PrintLog();
          break;
#if defined(ARDUINO_TEENSY41)
        case 'i':
          ScanI2C();
          break;
        case 'b':
          OC::PresetBus::DebugDump();
          break;
        case 'v':
          OC::PresetBus::SetVerbose(!OC::PresetBus::Verbose());
          Serial.printf("PresetBus verbose = %d\n", OC::PresetBus::Verbose());
          break;
#endif
        case 'l':
          Serial.println(" -=- LittleFS -=- ");
          PhzConfig::listFiles();
          break;
        case 's':
          Serial.println(" -=- SD Card -=- ");
          PhzConfig::listFiles(SD);
          break;
        case '?': {
          // dump the CrashReport log
          File cl = PhzConfig::myfs.open("CRASH.LOG", FILE_READ);
          if (cl) {
            Serial.println("*** CRASH.LOG ***");
            while(cl.available()) {
              c = cl.read();
              Serial.print(c);
            }
            cl.close();
          } else
            Serial.println("*** no CRASH.LOG found ***");
          break;
        }

        // main framebuffer capture request
        case ' ':
          capreq = true;
        default: // no wildcards
          break;
      }
    } while (Serial.available() > 0); // todo: yield after a limit
    /* not unlocked yet */
    else {
      static constexpr uint32_t PEW = FOURCCS("Pew!");
      static uint32_t unlock_shift = 0;
      unlock_shift = (unlock_shift << 8) | (uint8_t)Serial.read();
      if (unlock_shift == PEW) {
        unlocked = true;
        Serial.println("Pew!");
      }
    };

    if (capreq) {
      display::frame_buffer.capture_request(capscreen);
      cap_idx = 0;
    }
  }
} // SerialHandler

FLASHMEM __attribute__((noinline))
void CaptureHandler() {
  static elapsedMicros cap_send_time = 0;
  // check for frame buffer to have capture data ready
  const uint8_t *capture_data = display::frame_buffer.captured();
  if (capture_data && cap_send_time > 950) {
    cap_send_time = 0;
    capture_data += cap_idx; // start where we left off

    // limit to n bytes every 950 micros
    const size_t chunk_size = 32;
    for (size_t i=0; i < chunk_size; i++) {
      uint8_t n = *capture_data++;
      if (n < 16) Serial.print("0");
      Serial.print(n, HEX);

      // 128x64 - 1 screenful, 1024 bytes
      if (++cap_idx >= display::frame_buffer.kFrameSize) {
        // we're done sending this one
        Serial.println();
        Serial.flush();
        cap_idx = 0;
        display::frame_buffer.capture_retire();
        break;
      }
    }
  }

}

void Redraw() {
  using namespace OC;
  static uint32_t menu_draw_count = 0;

  GRAPHICS_BEGIN_FRAME(false); // Don't busy wait
  if (UI_MODE_APP_SETTINGS == ui_mode) {
    // Only draw the App menu here...
    // Handle events and process state changes elsewhere.
    ui.AppSettings(true);

  } else if (OC::PresetBusUI::Active()) {
    OC::PresetBusUI::Draw();
  } else { // if (UI_MODE_MENU == ui_mode) {
    OC_DEBUG_RESET_CYCLES(menu_draw_count, 512, DEBUG::MENU_draw_cycles);
    OC_DEBUG_PROFILE_SCOPE(DEBUG::MENU_draw_cycles);
    app_switcher.current_app()->Draw(ui_mode);
    ++menu_draw_count;
  }
  GRAPHICS_END_FRAME();
}

namespace HS {
//static elapsedMicros midi_timeout = 0;

#if defined(ARDUINO_TEENSY41)
void SendMIDIThru(const MIDIMessage &msg, uint8_t exclude_mask) {
  exclude_mask |= midi_thru_disable;

  if (msg.message == midi::SystemExclusive) {
    // if (~exclude_mask & mMaskSerial)
    //   MIDI1.sendSysEx(HS::frame.MIDIState.syxlen, HS::frame.MIDIState.syxdata, true);
    if (~exclude_mask & mMaskUSBDev)
      usbMIDI.sendSysEx(HS::frame.MIDIState.syxlen, HS::frame.MIDIState.syxdata, true);
    return;
  }

  // MIDI monitor: log thru traffic as OUT (only if some port will send it)
  if (msg.message != midi::Clock &&
      (~exclude_mask & (mMaskUSBDev | mMaskUSBHost | mMaskUSBHost2 | mMaskSerial)))
    MidiLog::Push(true, msg.message, msg.channel, msg.data1, msg.data2);

  if (~exclude_mask & mMaskUSBDev) {
    usbMIDI.send(msg.message, msg.data1, msg.data2, msg.channel, 0);
  }
  if (~exclude_mask & mMaskUSBHost) {
    usbHostMIDI[0].send(msg.message, msg.data1, msg.data2, msg.channel);
  }
  if (~exclude_mask & mMaskUSBHost2) {
    usbHostMIDI[1].send(msg.message, msg.data1, msg.data2, msg.channel);
  }
  if (~exclude_mask & mMaskSerial) {
    MIDI1.send((midi::MidiType)msg.message, msg.data1, msg.data2, msg.channel);
  }
  if (~exclude_mask & mMaskBus) {
    OC::PresetBus::QueueMidiTx(msg.message, msg.channel, msg.data1, msg.data2);
  }
}

FLASHMEM void ProcessBusMIDI() {
  HS::IOFrame &f = HS::frame;
  const bool clkrx = ~midi_clkrx_disable & mMaskBus;
  const bool msgrx = ~midi_msgrx_disable & mMaskBus;

  uint8_t status, d1, d2;
  while (OC::PresetBus::ReadMidiRx(status, d1, d2)) {
    const uint8_t type = (status >= 0xF8) ? status : (status & 0xF0);
    const uint8_t buses = (status >= 0xF8) ? 0x8 : (status & 0x0F);
    for (uint8_t bit = 0; bit < 4; ++bit) {
      if (!(buses & (0x8 >> bit))) continue;
      const MIDIMessage msg = { uint8_t(bit + 1), type,
                                uint8_t(d1 & 0x7F), uint8_t(d2 & 0x7F) };
      if (type >= 0xF8) {
        if (clkrx) f.MIDIState.ProcessMIDIMsg(msg);
      } else if (msgrx) {
        f.MIDIState.ProcessMIDIMsg(msg);
      }
      SendMIDIThru(msg, mMaskBus);
      OC::app_switcher.current_app()->HandleMIDIMessage(msg);
      if (type >= 0xF8) break;
    }
  }
}
#endif

template <typename T1>
void ProcessMIDI(T1 &device) {
    HS::IOFrame &f = HS::frame;

    uint8_t thrumask = 0;
    // who needs types? we have pointers!
    if ((void*)&device == (void*)&usbMIDI) thrumask = mMaskUSBDev;
#if defined(ARDUINO_TEENSY41)
    if ((void*)&device == (void*)&usbHostMIDI[0]) thrumask = mMaskUSBHost;
    if ((void*)&device == (void*)&usbHostMIDI[1]) thrumask = mMaskUSBHost2;
    if ((void*)&device == (void*)&MIDI1) thrumask = mMaskSerial;
    // Serial-to-Serial Thru still happens in the library, if enabled
#endif

    const bool clkrx = ~midi_clkrx_disable & thrumask;
    const bool msgrx = ~midi_msgrx_disable & thrumask;

    while (device.read()) {
      const MIDIMessage msg = {
        device.getChannel(),
        device.getType(),
        device.getData1(),
        device.getData2()
      };

      // MIDI monitor: log everything received except the floods (Clock,
      // Active Sensing) and SysEx (reserved for the display transport).
      if (msg.message != midi::Clock
          && msg.message != midi::ActiveSensing
          && msg.message != midi::SystemExclusive)
        MidiLog::Push(false, msg.message, msg.channel, msg.data1, msg.data2);

      switch (msg.message) {
        case midi::SystemExclusive: {
          f.MIDIState.syxlen = device.getSysExArrayLength();
          // cache the data pointer
          f.MIDIState.syxdata = device.getSysExArray();
          // cache the data for apps to consume
          // uint8_t* payload = device.getSysExArray();
          // memcpy(f.MIDIState.syxdata, payload, f.MIDIState.syxlen);
          continue; // don't send to Thru
        }

        case midi::ProgramChange:
          if (msg.channel == f.MIDIState.pc_channel || f.MIDIState.pc_channel == f.MIDIState.PC_OMNI) {
            OC::ui.Inject(UI::EVENT_MISC, UI::MISC_PRESET_LOAD, msg.data1, 0);
          }
          break;

        case midi::Clock:
        case midi::Start:
        case midi::Continue:
        case midi::Stop:
        case midi::SongPosition:
          if (clkrx) f.MIDIState.ProcessMIDIMsg(msg); // receive it
            break;

        default:
          if (msgrx && (msg.message >> 4) != 0xF) f.MIDIState.ProcessMIDIMsg(msg); // receive it
            break;
      }

#if defined(ARDUINO_TEENSY41)
      // send it along
      SendMIDIThru(msg, thrumask);
#endif
      OC::app_switcher.current_app()->HandleMIDIMessage(msg);
    }
}

} // namespace HS

/*  ---------    main loop  --------  */
FLASHMEM __attribute__((noinline)) void loop() {
  using namespace OC;

  CORE::FlushTasks();
  CORE::queue_max = 0;
  CORE::app_isr_enabled = true;
  CORE::display_update_enabled = true;
  CORE::app_loop_enabled = true;
  uint32_t last_redraw_time = 0;

  while (true) {
    ++loop_counter;
#if defined(__IMXRT1062__)
    watchdog_feed();
#endif
#if defined(ARDUINO_TEENSY41)
    thisUSB.Task();
#endif

    if (Serial) {
      SerialHandler();
      CaptureHandler();
    }

    // Take care of queued tasks from ISR - frequently!
    OC::CORE::FlushTasks();

    // Refresh display
    if (MENU_REDRAW && CORE::display_update_enabled) {
      Redraw();
      MENU_REDRAW = 0;
      last_redraw_time = ui.ticks();
    }

    OC::CORE::FlushTasks();

    // Run current app
    if (CORE::app_loop_enabled)
      app_switcher.current_app()->DispatchLoop();

    // give frame cap another chance in here
    if (Serial) {
      CaptureHandler();
    }

    // -- Process MIDI
    //HS::midi_timeout = 0;
    // top-level MIDI-to-CV handling - alters frame outputs
    HS::ProcessMIDI(usbMIDI);
#if defined(ARDUINO_TEENSY41)
    HS::ProcessMIDI(usbHostMIDI[0]);
    HS::ProcessMIDI(usbHostMIDI[1]);
    if (MIDI_Uses_Serial8) HS::ProcessMIDI(MIDI1);
    thisUSB.Task();
    HS::ProcessBusMIDI();
#ifdef USB_GAMEPAD
    // gamepad is a lot like midi, too
    ProcessGamepad(joystick);
#endif
#endif

    OC::CORE::FlushTasks();
    OC::PresetEngine::Process();
    OC::PresetBus::Task();
    OC::PresetBusUI::Task();

    // UI events
    if (UI_MODE_APP_SETTINGS == ui_mode) {
      if (!ui.AppSettings(false)) {
        // exit menu, resume app
        ui_mode = UI_MODE_MENU;
      }
    } else {
      UiMode mode = ui.DispatchEvents(app_switcher.current_slot());

      // State transition for app
      if (mode != ui_mode) {
        if (UI_MODE_SCREENSAVER == mode)
          app_switcher.current_app()->DispatchAppEvent(APP_EVENT_SCREENSAVER_ON);
        else if (UI_MODE_SCREENSAVER == ui_mode)
          app_switcher.current_app()->DispatchAppEvent(APP_EVENT_SCREENSAVER_OFF);
        else if (UI_MODE_APP_SETTINGS == mode)
          app_switcher.current_app()->DispatchAppEvent(APP_EVENT_SUSPEND);

        ui_mode = mode;
      }
    }

    if (ui.ticks() - last_redraw_time > REDRAW_TIMEOUT_MS)
      MENU_REDRAW = 1;

#ifdef MTP_INTERFACE
    // handle MTP Disk requests
    MTP.loop();
#endif

  } // while true
}
