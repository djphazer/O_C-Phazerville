---
layout: default
---
# Octopus

_Octopus_ is a bank of **eight triangle LFOs on one global rate**, inspired by banks of free-running analog LFOs. The LFOs are spread over many octaves at irregular, non-integer ratios, so their combined pattern practically never repeats. A slow **drift** imitates the component tolerances of analog oscillators.

In the **SYNC** modes the same eight LFOs lock to a clock at fixed divisions, without any drift. Every output can be customized: its speed, its signal **source** (rectified, min/max, cascaded triggers, 4-bit random steps), level, polarity and CV amount.

Octopus is made for the O.R.N.8 (Teensy 4.1, eight outputs).

![Octopus main page in FREE mode](images/Octopus-FREE.gif)

### Outputs and display

Outputs **A–H** run from the **slowest (A)** to the **fastest (H)** LFO. The bars on the screen show the outputs in the same order, left to right. In the I/O view they are named `LFO A` … `LFO H`.

In FREE mode, the bottom line shows the cycle time of the slowest LFO (left), the frequency of the fastest LFO (right) and the drift state (middle, highlighted when on). In SYNC mode it shows the tempo, the clock source with a flashing clock symbol on every pulse, and the slowest division.

A dot under a bar marks an output that differs from the defaults.

### Modes

| Mode   | Outputs A … H                                       |
| ------ | --------------------------------------------------- |
| `FREE` | Free-running, 10 Hz (H) down to ~94 s (A) at rate 0; ~160 Hz to ~25 min across the rate range |
| `BIN`  | /32, /16, /8, /4, /2, 1, x2, x4 (per beat)          |
| `ODD`  | /16, /13, /11, /7, /5, /3, 1, x2                    |
| `TRI`  | /48, /24, /12, /6, /3, 1, x3/2, x3                  |
| `BARS` | 128, 64, 32, 16, 8, 4, 2, 1 bars (4/4)               |

In the SYNC modes all LFOs are derived from one shared beat position, so they never drift apart and meet on common downbeats. The position is interpolated over pairs of clock pulses, so swung clocks move smoothly. If the clock stops, the LFOs wait. A reset trigger that arrives up to 2 ms after a clock pulse refers to that pulse; otherwise the next pulse becomes the downbeat.

### Controls

|       | Left Encoder                            | Right Encoder                                             |
| ----- | --------------------------------------- | --------------------------------------------------------- |
| TURN  | Rate (FREE only, 1/16 octave steps)      | Select an output (arrow under the bar; after 4 s it turns into a short line, the next turn makes it an arrow there again) |
| PRESS | Drift on/off (FREE only)                | Edit the selected output                                  |

|                 | Function                                                                 |
| --------------- | ------------------------------------------------------------------------ |
| A               | Reset (FREE: restart all LFOs, SYNC: the next clock pulse becomes the downbeat; the LFOs wait at the start until then) |
| B               | Hold on/off (latching)                                                   |
| X               | FREE ↔ last used SYNC grid; while editing an output: all its values back to the defaults |
| Y               | Polarity of the selected output, or the default for all outputs if none is selected |
| Z               | Internal clock: Stop → Arm → Start                                       |
| A + right enc   | Mode: FREE / BIN / ODD / TRI / BARS                                      |
| X + left enc    | Default drift amount                                                     |
| X + right enc   | CV amount (attenuverter) of the selected output, or the default          |
| Y + left enc    | Output level of the selected output, or the default                      |
| X + Y           | Defaults page on/off                                                     |
| A + B           | Internal clock setup (BPM etc.); A or B closes it                        |

Holding an encoder while turning changes values in steps of 10.

### Editing an output

Select an output with the right encoder and press it. While editing, the bar blinks (filled / outline) as long as the output differs from the defaults.

|       | Left Encoder                          | Right Encoder                       |
| ----- | ------------------------------------- | ----------------------------------- |
| TURN  | Parameter: Speed, Source, Level, CV Atten | Value                             |
| PRESS | Parameter back to the default (X: all parameters of this output) | Done (the output stays selected) |

| Parameter | Meaning |
| --------- | ------- |
| `Speed`   | FREE: run at the speed of another output (A–H). The output keeps its own phase and drift, so it slowly moves against the original. SYNC: any division of any grid, /512 … x4. |
| `Source`  | `LFO`: the triangle. `Rect`: full-wave rectified (twice the rate). `Min` / `Max`: lower / higher of this and the next faster output. `Trig`: cascaded triggers – a pulse whenever this LFO rises through zero while the next faster one is positive. `Rnd`: 4-bit stepped voltage from the signs of four neighbouring outputs, starting at this one (E–H for F, G and H), like an R-2R ladder. |
| `Level`   | Output level, 1–10 V peak. On hardware with a smaller range (e.g. -3…+6 V) the waveform is scaled down to fit instead of being clipped. |
| `CV Atten` | How much the rate CV affects this output (-100 … +100 %). |

A white dot before a value marks the default; such a value follows the defaults page. Turning a value back to the default makes it follow the defaults again. While a value differs from its default, the header shows the default with a dot.

### I/O

|     | Function |
| --- | -------- |
| CV  | Rate CV on the selected input (default CV1). FREE: 1 V/octave. SYNC: phase offset of all LFOs, 5 V = one full cycle. Below the `Hold below` voltage all LFOs stop. |
| TR  | Clock (if `Clock` is TR1–TR4) and Reset (default TR2) |
| OUT | A–H: the eight outputs, slowest to fastest |

### Defaults page (X + Y)

| Setting      | Meaning |
| ------------ | ------- |
| `CV In`      | Rate CV input: Off, CV1–CV8 |
| `CV Atten`   | Default CV amount, -100 … +100 % |
| `Hold below` | All LFOs stop while the (attenuated) CV is below this voltage (Off, -0.5 … -6.0 V, 50 mV hysteresis) |
| `Drift`      | Fixed detune per LFO plus a slow random walk, 0–100 % (max ±7 %, the order of the LFOs never changes) |
| `Clock`      | SYNC clock: `INT` (Phazerville internal clock, see [Clock Setup](Clock-Setup)) or TR1–TR4 |
| `PPQN`       | Pulses per beat for an external clock: 1, 2, 4, 8, 12, 24 |
| `Reset`      | SYNC reset input: Off, TR1–TR4 |
| `Level`      | Default output level, 1–10 V |

Polarity is toggled with the **Y** button.

### Saving

Settings are saved with the other apps: open the App Menu (hold Z or A and press the right encoder) and long-press the right encoder. The tempo of the internal clock belongs to Phazerville's global clock and is not stored by Octopus.
