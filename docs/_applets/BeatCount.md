---
layout: default
---
# BeatCount

![BeatCount counting 4/4 from bar 7 to bar 9](images/BeatCount.gif)

**BeatCount** is a bar counter for **Quadrants** (Teensy 4.1 / O.R.N.8). It shows where you are in the track as `bar : beat : quarter`, with one circle per beat and four phrase boxes for 32 bars, so you can see when the next 8-bar phrase starts. It also has two outputs, each a beat clock (/16 … x8) or a restart trigger (RST).

*Padbangers addition. Full manual: [English](https://github.com/padbangers/O_C-Phazerville/blob/octopus/manual/beatcount/Padbangers-Beat-Counter-1.0-Manual-EN.pdf) · [Deutsch](https://github.com/padbangers/O_C-Phazerville/blob/octopus/manual/beatcount/Padbangers-Beat-Counter-1.0-Handbuch.pdf)*

### Display
![BeatCount in 7/8, 12/8 and 13/16](images/BeatCount-signatures.png)

* **Time signature** (top left): beats per bar 1–16 / note value 2, 4, 8, 16.
* **Phrase boxes** (top right): one box per 8 bars, 32 bars in all. Finished phrases are filled, the current one blinks, the rest are empty. All four are empty while the counter waits for the first clock.
* **Beat circles:** the current beat is filled and flashes as it starts; beat 1 carries a dot. Up to 8 beats sit in one row, more are split over two rows (12 = 6 + 6, 13 = 7 + 6, 16 = 8 + 8).
* **Counter:** `bar : beat : quarter` in fixed-width digits. The quarter field (1–4) is interpolated when there are fewer than 4 clock pulses per beat.

### Counting
![Waiting for the first clock at 1:1:1](images/BeatCount-waiting.png) ![Bar 25: three phrases done](images/BeatCount-phrases.png)

* **Clock:** pulses at the clock input (T1 by default) are counted directly, at the **PPQN set in Clock Setup** (A + B buttons; the number after the slash, factory default 4). The PPQN always refers to quarter notes, so in x/8 at 24 PPQN one beat is 12 pulses.
* **Internal clock:** if no pulses arrive at the clock input for 2 s and the internal clock is running, BeatCount follows the internal clock.
* **Downbeat:** the first clock after power-up, a reset or a stop is 1:1:1.
* **Reset:** the next clock is the downbeat. A reset up to 5 ms after a clock makes that clock the downbeat.
* **Stop:** no clock for four times the last pulse interval (at least 2 s), or the internal clock starting or stopping, goes back to 1:1:1.
* **Count mode:** *End* counts bars up to 992 and wraps; *Phr* (phrase) counts 1–32 and starts over.

### I/O

|        | 1/3 | 2/4 |
| ------ | :-: | :-: |
| TRIG   | Clock | Reset |
| CV INs | N/A | N/A |
| OUTs   | Out A setting (default: beat clock x1) | Out B setting (default: RST) |

### UI Controls
* Rotate Encoder: move the cursor: beats per bar, note value, then on to page 2 (Out A, Out B, count mode)
* Push Encoder: edit the value
* Slot button while editing: restart the count (next clock is the downbeat)

### Page 2: settings
![BeatCount settings page](images/BeatCount-settings.png)

Move the cursor past the note value. The time signature and phrase boxes stay on top; the count goes on running and is shown as text at the bottom.

| Setting | Default | |
| --- | --- | --- |
| Out A | x1 | `RST /16 /8 /6 /4 /3 /2 x1 x2 x3 x4 x6 x8`, turning right goes faster. **RST:** a trigger when the count starts again at 1:1:1 (first clock after power-up, a reset or a stop), e.g. to reset a sequencer. **/16 … x8:** beat clock, the counted beat (the note value) divided or multiplied. Multiplying needs enough clock pulses per beat; dividing counts beats since the last start or reset, across bar lines. |
| Out B | RST | Same choices as Out A. |
| Count | End | `End` = endless, `Phr` = phrase (bars 1–32) |

All settings, including the Clock Setup PPQN, are saved with the Quadrants preset.

### Source
`software/src/applets/BeatCount.h`, self-contained. The counter logic and drawing code are `constexpr` and checked at compile time with `static_assert`s, so a change that breaks counting doesn't build.
