// Copyright (c) 2026, padbangers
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

// BeatCount: bar:beat:quarter counter with pulsing beat circles, for Quadrants.
// Counts Clock(0): the clock input (trigger 1 by default) at the PPQN set in
// Clock Setup, or the internal clock when Clock Setup has a multiplier on this
// channel. Reset on trigger 2 by default; Reset() (e.g. internal clock start),
// a reset input and a clock timeout all go back to 1:1:1.
// Out A: the beat, divided or multiplied (/16 ... x8, ClkDivMult as in Clock
// Divider; default x1). Out B: one trigger every 1..32 bars, on the downbeat
// (default every 4 bars).
// Four phrase boxes of 1..16 bars each (default 8).
// Page 1 (cursor on the time signature): the counter. Page 2 (cursor further
// right): Out A, Out B, the phrase length and the count mode (endless up to 999,
// or phrase: 4 phrases, then 1 again).
//
// The counter and drawing code below is constexpr where it can be, and checked
// at compile time by the static_asserts at the end of the beatcount namespace.

#pragma once
#include <stdint.h>

// The drawing helpers are forced inline so they end up in the caller (the
// applet's View(), which the firmware keeps in flash). Section attributes on
// template instances get lost with LTO.
#define BEATCOUNT_UI constexpr inline __attribute__((always_inline))

namespace beatcount {

// Note values for the time signature denominator
static constexpr uint8_t kNote[] = { 2, 4, 8, 16 };
static constexpr int kNoteCount = sizeof(kNote) / sizeof(kNote[0]);

static constexpr int kMaxBeats = 16;
static constexpr int kPhraseBarsDefault = 8;  // bars per phrase box
static constexpr int kPhraseBarsMax = 16;
static constexpr int kPhrases = 4;        // 4 phrase boxes, then they start over
static constexpr int kMaxBars = 999;      // endless count wraps to 1 after this (3 digits)
// phrase count mode: 1 .. 4 phrases, then 1 again
constexpr int PhraseCycleBars(int phrase_bars) { return phrase_bars * kPhrases; }
static constexpr uint32_t kResetWindow = 83;  // ticks (~5 ms): a reset this late still counts the last clock as the downbeat
static constexpr uint32_t kPulseTicks = 1700; // ~100 ms flash of the current beat
// No clock for this long counts as a stop: back to 1:1. At least 2 s, or four
// times the last clock interval for slow clocks.
static constexpr uint32_t kMinStopTicks = 33333;

static_assert(kMaxBars <= 999, "bar field has 3 digits");
static_assert(PhraseCycleBars(kPhraseBarsMax) <= kMaxBars, "phrase count fits the bar field");

// Pulses per quarter note that Clock(0) delivers: the tocks of the running
// clock when Clock Setup has a multiplier on the channel (xN = N per quarter;
// a division counts each tock as one pulse), else the clock input at the
// Clock Setup PPQN.
constexpr int ClockPPQN(bool running, int multiply, int ppqn) {
  if (running && multiply != 0) return multiply > 0 ? multiply : 1;
  return ppqn > 0 ? ppqn : 1;
}

// Clock pulses per counted beat. A beat is one note of the denominator;
// the clock is counted in pulses per quarter. Coarse clocks (e.g. 1 PPQN in x/8)
// count every pulse as one beat.
constexpr int PulsesPerBeat(int ppqn, int note) {
  const int ppb = (ppqn * 4) / note;
  return ppb < 1 ? 1 : ppb;
}

enum Event : uint8_t {
  EVENT_NONE = 0,
  EVENT_BEAT = 1,
  EVENT_BAR = 2,
};

// Out A rate as a position: 0 = x1, -1 .. -15 = /2 .. /16, 1 .. 7 = x2 .. x8,
// so turning right goes faster. ClkDivMult steps: > 0 divide, < 0 multiply.
static constexpr int kRateMin = -15, kRateMax = 7;
constexpr int RateSteps(int pos) { return pos <= 0 ? 1 - pos : -(pos + 1); }
constexpr int StepRate(int pos, int dir) {
  pos += dir;
  return pos < kRateMin ? kRateMin : (pos > kRateMax ? kRateMax : pos);
}
// Stored in 5 bits, two's complement, so 0 (an earlier preset) loads x1
constexpr int SaveRate(int pos) { return pos & 0x1F; }
constexpr int LoadRate(int stored) {
  const int pos = stored >= 16 ? stored - 32 : stored;
  return pos < kRateMin || pos > kRateMax ? 0 : pos;
}

// Out B: a trigger on the downbeat of every Nth bar since the count started,
// any N from 1 to 32
static constexpr int kOutBMax = 32;
static constexpr int kOutBDefault = 4;
// Stored in 6 bits; 0 = a preset of an earlier version, which kept a 3-bit
// index into { 1, 2, 4, 8, 16, 32 } (stored ^ 2, so 0 was every 4 bars)
static constexpr uint8_t kLegacyBars[] = { 1, 2, 4, 8, 16, 32 };
constexpr int SaveOutB(int n) { return n; }
// (33..63 are never written; they read the legacy field like 0 does)
constexpr int LoadOutB(int stored, int legacy) {
  if (stored >= 1 && stored <= kOutBMax) return stored;
  const int idx = legacy ^ 2;
  return idx < 6 ? kLegacyBars[idx] : kOutBDefault;
}
// for older firmware: its 3-bit index if out_b is one of its values, else 0 (= every 4 bars)
constexpr int SaveLegacyOutB(int n) {
  for (int i = 0; i < 6; ++i) if (kLegacyBars[i] == n) return i ^ 2;
  return 0;
}
// Phrase length: stored in 5 bits, 0 (an earlier preset) = 8 bars
constexpr int SavePhrase(int bars) { return bars; }
constexpr int LoadPhrase(int stored) {
  return stored >= 1 && stored <= kPhraseBarsMax ? stored : kPhraseBarsDefault;
}

struct Counter {
  int beats = 4;          // numerator
  int pulses_per_beat = 1;
  int max_bars = kMaxBars; // kMaxBars (endless) or PhraseCycleBars()

  uint32_t run = 0;       // bars since the downbeat, 0-based, never wraps in practice:
                          // phrase boxes and Out B follow this, not the shown bar
  int bar = 0;            // 0-based, shown: run % max_bars
  int beat = 0;           // 0-based
  int sub = 0;            // pulse within the beat
  bool started = false;   // has seen a clock since the last reset
  bool armed = true;      // next clock is the downbeat
  uint32_t ticks_since_clock = 0xFFFFFFFF;
  uint32_t pulse = 0;     // flash countdown for the current beat
  uint32_t interval = 0;  // ticks between the last two clocks

  constexpr void Arm() { armed = true; }

  // endless or phrase count changed: show the running count in the new range
  constexpr void SetMaxBars(int n) {
    max_bars = n < 1 ? 1 : n;
    bar = (int)(run % (uint32_t)max_bars);
  }

  // Transport stopped: show 1:1 again, the next clock is the downbeat.
  constexpr void Stop() {
    run = 0;
    bar = beat = sub = 0;
    started = false;
    armed = true;
    pulse = 0;
    interval = 0;
    ticks_since_clock = 0xFFFFFFFF;
  }

  // quarter of the current beat, 0..3 (the third field, as on the Temps Utile),
  // from the pulses within the beat
  constexpr int Quarter() const { return sub * 4 / pulses_per_beat; }

  constexpr uint32_t StopTicks() const {
    const uint32_t slow = interval * 4;
    return slow > kMinStopTicks ? slow : kMinStopTicks;
  }

  constexpr void SetBeats(int n) {
    beats = n < 1 ? 1 : (n > kMaxBeats ? kMaxBeats : n);
    if (beat >= beats) beat = beats - 1;
  }
  constexpr void SetPulsesPerBeat(int ppb) {
    pulses_per_beat = ppb < 1 ? 1 : ppb;
    if (sub >= pulses_per_beat) sub = 0;
  }

  // One ISR tick. Returns a combination of Event flags.
  constexpr uint8_t Tick(bool clock, bool reset) {
    uint8_t events = EVENT_NONE;
    if (ticks_since_clock != 0xFFFFFFFF) ++ticks_since_clock;
    if (pulse) --pulse;
    // only once the tempo is known; after a single clock we are still at 1:1 anyway
    if (started && interval && !clock && ticks_since_clock > StopTicks()) Stop();

    if (reset) {
      if (!clock && started && ticks_since_clock <= kResetWindow) {
        // the reset arrived just after the clock: that clock was the downbeat
        // the real downbeat, not a wrapped bar 1 (Out B must still fire then)
        const bool already = run == 0 && beat == 0 && sub == 0;
        Downbeat();
        if (!already) events |= EVENT_BAR | EVENT_BEAT;
      } else {
        armed = true;
      }
    }

    if (clock) {
      if (started && ticks_since_clock != 0xFFFFFFFF) interval = ticks_since_clock;
      ticks_since_clock = 0;
      if (armed || !started) {
        Downbeat();
        events |= EVENT_BAR | EVENT_BEAT;
      } else if (++sub >= pulses_per_beat) {
        sub = 0;
        events |= EVENT_BEAT;
        pulse = kPulseTicks;
        if (++beat >= beats) {
          beat = 0;
          events |= EVENT_BAR;
          ++run;
          bar = (int)(run % (uint32_t)max_bars);
        }
      }
    }
    return events;
  }

private:
  constexpr void Downbeat() {
    armed = false;
    started = true;
    run = 0;
    bar = beat = sub = 0;
    pulse = kPulseTicks;
  }
};

// Out B fires on the downbeat of bars 1, 1 + n, 1 + 2n ... since the downbeat,
// whatever the shown count does when it wraps
constexpr bool BarsOut(const Counter &c, uint8_t events, int n) {
  return (events & EVENT_BAR) && c.run % (uint32_t)n == 0;
}

// ---------------------------------------------------------------------------
// Drawing. G needs Rect(x, y, w, h), in applet coordinates (64 px wide).

template <typename G>
BEATCOUNT_UI void FillCircle(G &g, int cx, int cy, int r) {
  for (int dy = -r; dy <= r; ++dy) {
    int dx = 0;
    while ((dx + 1) * (dx + 1) + dy * dy <= r * r + r) ++dx;
    g.Rect(cx - dx, cy + dy, 2 * dx + 1, 1);
  }
}

template <typename G>
BEATCOUNT_UI void RingCircle(G &g, int cx, int cy, int r) {
  // outline only: rows of the disc minus the inner disc
  for (int dy = -r; dy <= r; ++dy) {
    int dx = 0;
    while ((dx + 1) * (dx + 1) + dy * dy <= r * r + r) ++dx;
    int ix = -1;
    const int ri = r - 1;
    if (dy * dy <= ri * ri + ri) {
      ix = 0;
      while ((ix + 1) * (ix + 1) + dy * dy <= ri * ri + ri) ++ix;
    }
    if (ix < 0) {
      g.Rect(cx - dx, cy + dy, 2 * dx + 1, 1);
    } else {
      g.Rect(cx - dx, cy + dy, dx - ix, 1);
      g.Rect(cx + ix + 1, cy + dy, dx - ix, 1);
    }
  }
}

// Beat circles: one per beat of the bar. The current beat is filled and flashes
// a bit bigger right after it starts; beat 1 carries a dot when it isn't current.
// Up to 8 beats sit in one row; more are split evenly over two rows whose
// columns line up (12 = 6 + 6, 13 = 7 + 6, 16 = 8 + 8). The circle size follows
// the row length. Area: y = top .. top + 18
struct BeatLayout {
  int per_row, rows, pitch, r;
  constexpr BeatLayout(int beats)
    : per_row(0), rows(beats > 8 ? 2 : 1), pitch(8), r(3) {
    per_row = (beats + rows - 1) / rows;
    if (rows == 1 && per_row <= 4) { pitch = 16; r = 5; }
    else if (rows == 1 && per_row <= 6) { pitch = 10; r = 4; }
    else if (per_row <= 6) pitch = 10;
  }
  constexpr int x0() const { return (64 - per_row * pitch) / 2 + pitch / 2; }
};

template <typename G>
BEATCOUNT_UI void DrawBeats(G &g, int top, int beats, int current, bool pulse) {
  const BeatLayout l(beats);
  for (int i = 0; i < beats; ++i) {
    const int row = i / l.per_row;
    const int cx = l.x0() + (i % l.per_row) * l.pitch;
    const int cy = l.rows == 1 ? top + 8 : top + 4 + row * 10;

    if (i == current) {
      FillCircle(g, cx, cy, pulse ? l.r + 1 : l.r);
    } else {
      RingCircle(g, cx, cy, l.r);
      if (i == 0) {
        if (l.r >= 5) g.Rect(cx - 1, cy - 1, 3, 3);
        else g.Rect(cx, cy, 1, 1);
      }
    }
  }
}

// Phrase indicator for phrase mixing: one small box per phrase (1..16 bars),
// four in all, then they start over. Follows the bars since the downbeat, so
// it stays in step when the shown count wraps. Finished phrases are filled, the
// current one blinks, later ones are empty. Area: x .. x + 26, y .. y + 6
static constexpr int kPhraseBoxW = 6, kPhraseBoxH = 7;

template <typename G>
BEATCOUNT_UI void DrawPhrases(G &g, int x, int y, uint32_t run, int phrase_bars, bool started, bool blink_on) {
  const int w = kPhraseBoxW, h = kPhraseBoxH, gap = 1;
  const int current = started ? (int)((run / (uint32_t)phrase_bars) % kPhrases) : -1;
  for (int i = 0; i < kPhrases; ++i, x += w + gap) {
    if (i < current || (i == current && blink_on)) {
      g.Rect(x, y, w, h);
    } else {
      g.Rect(x, y, w, 1);
      g.Rect(x, y + h - 1, w, 1);
      g.Rect(x, y + 1, 1, h - 2);
      g.Rect(x + w - 1, y + 1, 1, h - 2);
    }
  }
}

// One 7-segment digit, w x h, stroke t. The 1 has a flag and a foot so that
// every digit fills the same cell.
static constexpr uint8_t kSegments[10] = { 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f };

template <typename G>
BEATCOUNT_UI void DrawDigit(G &g, int x, int y, int w, int h, int t, int d) {
  const int mid = (h - t) / 2;
  if (d == 1) {
    const int sx = x + (w - t) / 2;
    g.Rect(sx, y, t, h);
    g.Rect(x + 1, y, sx - x - 1, t);
    g.Rect(x, y + h - t, w, t);
    return;
  }
  const uint8_t s = kSegments[d % 10];
  if (s & 0x01) g.Rect(x, y, w, t);                       // a
  if (s & 0x02) g.Rect(x + w - t, y, t, mid + t);         // b
  if (s & 0x04) g.Rect(x + w - t, y + mid, t, h - mid);   // c
  if (s & 0x08) g.Rect(x, y + h - t, w, t);               // d
  if (s & 0x10) g.Rect(x, y + mid, t, h - mid);           // e
  if (s & 0x20) g.Rect(x, y, t, mid + t);                 // f
  if (s & 0x40) g.Rect(x, y + mid, w, t);                 // g
}

// "bar:beat:quarter" in fixed fields: 3 bar digits (right-aligned), 1 or 2
// beat digits depending on the time signature and 1 quarter digit, so the
// counter only changes width with the time signature. Area: y = top .. top + 18
struct CounterLayout {
  static constexpr int h = 19, t = 2, gap = 2, colon = 2;
  int beat_digits, w, width;
  constexpr CounterLayout(int beats)
    : beat_digits(beats > 9 ? 2 : 1), w(beats > 9 ? 7 : 9),
      width((4 + beat_digits) * w + (1 + beat_digits) * gap + 2 * (gap + colon + gap)) {}
};

template <typename G>
BEATCOUNT_UI void DrawCounter(G &g, int top, int bar, int beat, int quarter, int beats) {
  const CounterLayout l(beats);
  const int w = l.w, h = l.h, t = l.t, gap = l.gap, colon = l.colon;
  int x = (64 - l.width) / 2;

  // bar field
  const int digits[3] = { bar / 100 % 10, bar / 10 % 10, bar % 10 };
  const int first = bar >= 100 ? 0 : (bar >= 10 ? 1 : 2);
  for (int i = 0; i < 3; ++i, x += w + gap)
    if (i >= first) DrawDigit(g, x, top, w, h, t, digits[i]);

  for (int field = 0; field < 2; ++field) {
    // colon
    g.Rect(x, top + 4, colon, colon);
    g.Rect(x, top + h - 4 - colon, colon, colon);
    x += colon + gap;
    if (field == 0) {
      // beat field
      if (l.beat_digits == 2) {
        if (beat >= 10) DrawDigit(g, x, top, w, h, t, beat / 10);
        x += w + gap;
      }
      DrawDigit(g, x, top, w, h, t, beat % 10);
      x += w + gap;
    } else {
      DrawDigit(g, x, top, w, h, t, quarter);
    }
  }
}

// ---------------------------------------------------------------------------
// Compile-time checks. Each one runs the counter (or a drawing routine) at
// compile time; the firmware doesn't build if one of them fails.
namespace check {

constexpr Counter Make(int beats, int ppb = 1, int max_bars = kMaxBars) {
  Counter c;
  c.SetBeats(beats);
  c.SetPulsesPerBeat(ppb);
  c.max_bars = max_bars;
  return c;
}
constexpr Counter Idle(Counter c, int ticks) {
  while (ticks-- > 0) c.Tick(false, false);
  return c;
}
// n clocks, `gap` idle ticks after each
constexpr Counter Clocks(Counter c, int n, int gap = 200) {
  while (n-- > 0) { c.Tick(true, false); c = Idle(c, gap); }
  return c;
}
// events of the next clock (or reset)
constexpr uint8_t NextClock(Counter c) { return c.Tick(true, false); }
constexpr Counter Reset(Counter c) { c.Tick(false, true); return c; }
constexpr uint8_t ResetEvents(Counter c) { return c.Tick(false, true); }
constexpr Counter ShrinkBeats(Counter c, int beats) { c.SetBeats(beats); return c; }
constexpr Counter Stopped(Counter c) { c.Stop(); return c; }
constexpr bool At(const Counter &c, int bar, int beat) { return c.started && c.bar == bar && c.beat == beat; }
// Out B triggers over `clocks` clocks, every `n` bars
constexpr int BarsFires(Counter c, int n, int clocks) {
  int fired = 0;
  while (clocks-- > 0) { if (BarsOut(c, c.Tick(true, false), n)) ++fired; }
  return fired;
}
// one Tick around the stop timeout: `before` ticks before it runs out
constexpr Counter NearStop(Counter c, int before) {
  c.ticks_since_clock = c.StopTicks() - before;
  c.Tick(false, false);
  return c;
}

constexpr Counter k44 = Make(4);

// counting
static_assert(!k44.started && k44.armed, "starts waiting for the first clock");
static_assert(NextClock(k44) == (EVENT_BAR | EVENT_BEAT), "first clock is the downbeat");
static_assert(At(Clocks(k44, 1), 0, 0), "first clock: 1:1");
static_assert(NextClock(Clocks(k44, 1)) == EVENT_BEAT, "second clock: next beat");
static_assert(At(Clocks(k44, 4), 0, 3), "fourth clock: 1:4");
static_assert(NextClock(Clocks(k44, 4)) == (EVENT_BAR | EVENT_BEAT), "fifth clock: next bar");
static_assert(At(Clocks(k44, 5), 1, 0), "fifth clock: 2:1");

// pulses per beat
static_assert(PulsesPerBeat(24, 4) == 24 && PulsesPerBeat(24, 8) == 12 && PulsesPerBeat(96, 16) == 24, "PPQN per note value");
static_assert(PulsesPerBeat(1, 8) == 1, "too coarse a clock: every pulse is a beat");
static_assert(PulsesPerBeat(1, 2) == 2, "half notes at 1 PPQN: 2 pulses");
// 5/8 with a 4 PPQN clock: 2 pulses per eighth
constexpr Counter k58 = Make(5, PulsesPerBeat(4, 8));
static_assert(NextClock(Clocks(k58, 1)) == EVENT_NONE, "5/8: second pulse of beat 1");
static_assert(At(Clocks(k58, 3), 0, 1), "5/8: third pulse is beat 2");
static_assert(At(Clocks(k58, 10), 0, 4) && Clocks(k58, 10).sub == 1, "5/8: last pulse of the bar");
static_assert(At(Clocks(k58, 11), 1, 0), "5/8: then the next bar");

// reset
static_assert(At(Clocks(Idle(Reset(Clocks(Make(3), 2)), 500), 1), 0, 0), "a late reset makes the next clock the downbeat");
static_assert(At(Idle(Reset(Clocks(Make(3), 2)), 500), 0, 1), "... and changes nothing before it");
static_assert([] { Counter c = Clocks(k44, 3); return c.Tick(true, true); }() == (EVENT_BAR | EVENT_BEAT),
              "reset and clock together: that clock is the downbeat");
// reset ~2.4 ms after the clock of 1:3: that clock was the downbeat
constexpr Counter kLate = Idle(Clocks(k44, 3, 0), 40);
static_assert(ResetEvents(kLate) == (EVENT_BAR | EVENT_BEAT) && At(Reset(kLate), 0, 0), "reset just after a clock moves it to 1:1");
static_assert(At(Clocks(Reset(kLate), 1), 0, 1), "... and counts on from there");
static_assert(ResetEvents(Idle(Clocks(k44, 1, 0), 10)) == EVENT_NONE, "late reset on the downbeat: no second trigger");
static_assert(ResetEvents(Idle(Clocks(k44, 3, 0), kResetWindow + 1)) == EVENT_NONE, "too late a reset waits for the next clock");

// bar wrap and count modes
static_assert(At(Clocks(Make(1), kMaxBars, 0), kMaxBars - 1, 0), "endless count: bar 999 ...");
static_assert(At(Clocks(Make(1), kMaxBars + 1, 0), 0, 0), "... then 1 again");
static_assert(At(Clocks(Make(4, 1, PhraseCycleBars(8)), 32 * 4, 0), 31, 3), "phrase count (8 bars): 32:4 ...");
static_assert(At(Clocks(Make(4, 1, PhraseCycleBars(8)), 32 * 4 + 1, 0), 0, 0), "... then 1:1 again");
static_assert(At(Clocks(Make(4, 1, PhraseCycleBars(7)), 28 * 4 + 1, 0), 0, 0), "7-bar phrases: 28 bars, then 1 again");
constexpr Counter WithMaxBars(Counter c, int n) { c.SetMaxBars(n); return c; }
static_assert(WithMaxBars(Clocks(Make(1), 40, 0), PhraseCycleBars(8)).bar == 7, "endless -> phrase: bar 40 shows as 8");
static_assert(WithMaxBars(WithMaxBars(Clocks(Make(1), 40, 0), 32), kMaxBars).bar == 39, "... and back: 40 again");

// time signature changes
static_assert(ShrinkBeats(Clocks(Make(7), 7), 3).beat == 2, "shorter bar: clamp to its last beat");
static_assert(At(Clocks(ShrinkBeats(Clocks(Make(7), 7), 3), 1), 1, 0), "... and the next clock starts the next bar");
// clock resolution: Clock Setup PPQN, or the multiplier of the running clock
static_assert(ClockPPQN(false, 0, 24) == 24 && ClockPPQN(true, 0, 24) == 24, "clock input: Clock Setup PPQN");
static_assert(ClockPPQN(false, 4, 24) == 24, "stopped clock: the input, whatever the multiplier");
static_assert(ClockPPQN(true, 4, 24) == 4 && ClockPPQN(true, -3, 24) == 1, "running clock with multiplier: its tocks");
static_assert(ClockPPQN(false, 0, 0) == 1, "PPQN 0: every pulse a quarter");
constexpr Counter WithPulsesPerBeat(Counter c, int ppb) { c.SetPulsesPerBeat(ppb); return c; }
static_assert(WithPulsesPerBeat(Clocks(Make(4, 24), 19, 0), 4).sub == 0, "coarser clock mid-beat: start the beat's pulses again");
static_assert(WithPulsesPerBeat(Clocks(Make(4, 24), 3, 0), 4).sub == 2, "... unless the pulse still fits");

// stop
static_assert(At(NearStop(Clocks(k44, 3), 1), 0, 2), "no stop before the timeout");
static_assert(!NearStop(Clocks(k44, 3), 0).started && At(Clocks(NearStop(Clocks(k44, 3), 0), 1), 0, 0),
              "stop after the timeout, then the next clock is the downbeat");
static_assert(Clocks(k44, 3).StopTicks() == kMinStopTicks, "fast clock: the minimum timeout");
static_assert(Clocks(k44, 2, 999).interval == 1000, "the clock interval is measured");
// 1 PPQN at 20 BPM: 3 s (50000 ticks) between clocks must not count as a stop
constexpr Counter WithInterval(Counter c, uint32_t interval) { c.interval = interval; return c; }
static_assert(WithInterval(k44, 50000).StopTicks() == 200000, "slow clock: four clock intervals");
static_assert(At(NearStop(WithInterval(Clocks(k44, 3), 50000), 1), 0, 2), "3 s between clocks is no stop");
static_assert(!NearStop(WithInterval(Clocks(k44, 3), 50000), 0).started, "... 4 x 3 s is");
static_assert(Clocks(k44, 1, 50000).started, "a single clock never times out (tempo unknown)");
static_assert(Stopped(Clocks(Make(3), 2)).armed && !Stopped(Clocks(Make(3), 2)).started, "explicit stop: back to 1:1, armed");

// quarters
static_assert(k44.Quarter() == 0, "stopped: quarter 1");
static_assert(Clocks(Make(4, 24), 1, 0).Quarter() == 0, "24 PPQN, pulse 1: quarter 1");
static_assert(Clocks(Make(4, 24), 7, 0).Quarter() == 1, "24 PPQN, pulse 7: quarter 2");
static_assert(Clocks(Make(4, 24), 19, 0).Quarter() == 3, "24 PPQN, pulse 19: quarter 4");
static_assert(Clocks(Make(4, 2), 2, 0).Quarter() == 2, "2 pulses per beat: quarters 1 and 3");
static_assert(Clocks(Make(4), 2, 999).Quarter() == 0, "1 pulse per beat: always quarter 1");

// Out A: every beat
static_assert(NextClock(Clocks(Make(4, 24), 1)) == EVENT_NONE && NextClock(Clocks(Make(4, 24), 24)) == EVENT_BEAT,
              "24 PPQN: a beat every 24 pulses");

// Out B: every n bars, on the downbeat (4/4, 1 PPQN)
static_assert(BarsFires(k44, 1, 4 * 8) == 8, "every bar");
static_assert(BarsFires(k44, 4, 4 * 8) == 2, "every 4 bars: bars 1 and 5");
static_assert(BarsFires(k44, 4, 4 * 4 + 1) == 2 && BarsFires(k44, 4, 4 * 4) == 1, "... the second on the downbeat of bar 5");
static_assert(BarsFires(Make(4, 1, PhraseCycleBars(8)), 32, 4 * 64) == 2, "every 32 bars, also across the phrase wrap");
static_assert(BarsFires(k44, 7, 4 * 21) == 3, "any n: every 7 bars, bars 1, 8, 15");
static_assert(BarsFires(Make(1, 1, PhraseCycleBars(7)), 5, 35) == 7, "every 5 bars across a 28-bar phrase wrap");
// across the endless wrap at 999: n = 7 goes on in step (bar 995 = run 994 = 7 * 142)
static_assert(BarsFires(Clocks(Make(1), 994, 0), 7, 7) == 1 && BarsFires(Clocks(Make(1), 994, 0), 7, 8) == 2,
              "Out B keeps its rhythm when the shown count wraps");
static_assert(BarsFires(Clocks(k44, 6), 4, 1) == 0 && BarsFires(Idle(Reset(Clocks(k44, 6)), 500), 4, 1) == 1,
              "a reset starts the bars again: trigger on the next downbeat");
static_assert(BarsOut(Reset(Idle(Clocks(k44, 6, 0), 40)), ResetEvents(Idle(Clocks(k44, 6, 0), 40)), 4),
              "reset just after a clock: trigger right away");
static_assert(NextClock(NearStop(Clocks(k44, 6), 0)) == (EVENT_BAR | EVENT_BEAT), "after a stop: the next clock is a downbeat");
// reset ~2.4 ms after the clock that wrapped a 7-bar phrase cycle to bar 1 (run 28):
// that clock becomes the downbeat, so Out B /8 must fire although 28 % 8 != 0
constexpr Counter kWrapped = Idle(Clocks(Make(4, 1, PhraseCycleBars(7)), 28 * 4 + 1, 0), 40);
static_assert(kWrapped.bar == 0 && kWrapped.run == 28, "the phrase cycle wrapped to bar 1");
static_assert(BarsOut(Reset(kWrapped), ResetEvents(kWrapped), 8), "reset just after a wrapped bar 1: trigger right away");
static_assert([] {
  for (int n = 1; n <= kOutBMax; ++n) if (LoadOutB(SaveOutB(n), 0) != n || SaveOutB(n) > 63) return false;
  return true;
}(), "Out B is saved and loaded in 6 bits");
static_assert([] {
  for (int i = 0; i < 6; ++i) if (LoadOutB(0, SaveLegacyOutB(kLegacyBars[i])) != kLegacyBars[i]) return false;
  return SaveLegacyOutB(7) == 0 && LoadOutB(0, SaveLegacyOutB(7)) == 4;
}(), "downgrade: older firmware reads 1/2/4/8/16/32, anything else as every 4 bars");
static_assert(LoadOutB(0, 0) == 4 && LoadOutB(0, 1 ^ 2) == 2 && LoadOutB(0, 5 ^ 2) == 32,
              "a preset of an earlier version: its 3-bit Out B");
static_assert(LoadOutB(0, 6 ^ 2) == kOutBDefault && LoadOutB(0, 7 ^ 2) == kOutBDefault && LoadOutB(40, 0) == 4, "an invalid stored value: the default");
static_assert([] {
  for (int n = 1; n <= kPhraseBarsMax; ++n) if (LoadPhrase(SavePhrase(n)) != n || SavePhrase(n) > 31) return false;
  return true;
}(), "phrase length is saved and loaded in 5 bits");
static_assert(LoadPhrase(0) == 8 && LoadPhrase(17) == 8, "an earlier preset or an invalid value: 8 bars");

// Out A rate
static_assert(RateSteps(0) == 1 && RateSteps(-1) == 2 && RateSteps(kRateMin) == 16, "x1, /2 ... /16");
static_assert(RateSteps(1) == -2 && RateSteps(kRateMax) == -8, "x2 ... x8 (never -1: that is x1 again)");
static_assert(StepRate(0, 1) == 1 && StepRate(0, -1) == -1, "turning right goes faster");
static_assert(StepRate(kRateMin, -1) == kRateMin && StepRate(kRateMax, 1) == kRateMax, "ends stop");
static_assert([] {
  for (int pos = kRateMin; pos <= kRateMax; ++pos) if (LoadRate(SaveRate(pos)) != pos) return false;
  return true;
}(), "Out A is saved and loaded in 5 bits");
static_assert(LoadRate(0) == 0 && LoadRate(SaveRate(kRateMax + 1)) == 0, "an earlier preset or an invalid value: x1");

// phrase boxes: count the filled ones
struct Recorder {
  int filled = 0;
  constexpr void Rect(int, int, int w, int h) { if (w == kPhraseBoxW && h == kPhraseBoxH) ++filled; }
};
constexpr int FilledPhrases(int run, bool started, bool blink_on, int phrase_bars = 8) {
  Recorder r;
  DrawPhrases(r, 0, 0, run, phrase_bars, started, blink_on);
  return r.filled;
}
static_assert(FilledPhrases(0, true, false) == 0 && FilledPhrases(0, true, true) == 1, "bar 1: first box blinks");
static_assert(FilledPhrases(8, true, false) == 1, "bar 9: first box done");
static_assert(FilledPhrases(31, true, false) == 3, "bar 32: three done, fourth blinks");
static_assert(FilledPhrases(32, true, false) == 0, "bar 33: starts over");
static_assert(FilledPhrases(5, false, true) == 0, "stopped: all empty");
static_assert(FilledPhrases(6, true, false, 7) == 0 && FilledPhrases(7, true, false, 7) == 1, "7-bar phrases: bar 8 starts the second");
static_assert(FilledPhrases(27, true, false, 7) == 3 && FilledPhrases(28, true, false, 7) == 0, "... bar 29 starts over");
static_assert(FilledPhrases(1, true, false, 1) == 1 && FilledPhrases(4, true, false, 1) == 0, "1-bar phrases: one box per bar");
// bar 999 -> 1 shown, but the boxes go on: run 999 with 7-bar phrases is box 3 (999 / 7 = 142 rem 5, 142 % 4 = 2)
static_assert(FilledPhrases(999, true, false, 7) == 2, "boxes keep counting across the endless wrap");

// layout: everything fits the 64 px applet
constexpr bool LayoutFits() {
  for (int beats = 1; beats <= kMaxBeats; ++beats) {
    const BeatLayout b(beats);
    if (b.per_row * b.rows < beats || b.per_row * b.pitch > 64 || b.rows * 10 > 20) return false;
    const CounterLayout c(beats);
    if (c.width > 64) return false;
  }
  return true;
}
static_assert(LayoutFits(), "beat circles and counter fit 64 px for every time signature");
static_assert(BeatLayout(16).per_row == 8 && BeatLayout(13).per_row == 7 && BeatLayout(12).per_row == 6, "two rows line up");

} // namespace check
} // namespace beatcount

#include "../util/clkdivmult.h"

class BeatCount : public HemisphereApplet {
public:
  enum Cursor {
    BEATS,      // page 1: time signature
    NOTE,
    OUT_A,      // page 2: Out A rate
    OUT_B,      //         Out B every n bars
    PHRASE,     //         bars per phrase box
    COUNT_MODE, //         endless or phrase count
    CURSOR_LAST = COUNT_MODE
  };

  const char* applet_name() {
    return "BeatCount";
  }
  const uint8_t* applet_icon() {
    return kIcon;
  }

  void Start();
  void Reset() { counter.Arm(); }

  // runs in the ISR; in flash like BitBeat/EnvSeq, RAM1 is full
  void Controller();

  void View();
  void AuxButton();
  void OnEncoderMove(int direction);
  uint64_t OnDataRequest();
  void OnDataReceive(uint64_t data);

protected:
  void SetHelp();

private:
  static constexpr uint8_t kIcon[8] = { 0xE7, 0xA7, 0xE7, 0x00, 0x00, 0xE7, 0xA5, 0xE7 };

  int cursor = 0;
  int beats = 4;
  int note_idx = 1;
  int rate = 0;          // Out A: beatcount::RateSteps(rate), x1 by default
  ClkDivMult out_a;
  int out_b = beatcount::kOutBDefault;           // Out B: every n bars
  int phrase_bars = beatcount::kPhraseBarsDefault; // bars per phrase box
  bool phrase = false;   // count 4 phrases, then 1 again
  beatcount::Counter counter;

  struct Painter {
    const BeatCount *a;
    __attribute__((always_inline)) void Rect(int x, int y, int w, int h) { if (w > 0 && h > 0) a->gfxRect(x, y, w, h); }
  };

  void DrawSettings();
  void ApplySettings();
};

FLASHMEM void BeatCount::Start() {
  beats = 4;
  note_idx = 1;   // x/4
  rate = 0;
  out_b = beatcount::kOutBDefault;
  phrase_bars = beatcount::kPhraseBarsDefault;
  phrase = false;
  counter = beatcount::Counter();
  ApplySettings();
}

FLASHMEM void BeatCount::Controller() {
  // Clock Setup (PPQN, multiplier, running) can change at any time, also when
  // a preset's clock data loads after the applets: follow it here
  const int ppqn = beatcount::ClockPPQN(HS::clock_m.IsRunning(), HS::clock_m.GetMultiply(io_offset),
                                        HS::clock_m.GetClockPPQN());
  counter.SetPulsesPerBeat(beatcount::PulsesPerBeat(ppqn, beatcount::kNote[note_idx]));

  const uint8_t events = counter.Tick(Clock(0), Clock(1));
  const bool beat = events & beatcount::EVENT_BEAT;
  // dividing counts beats from the downbeat, so /n fires on it; not on a
  // wrapped bar 1 (999 or a phrase cycle), where it would lose step
  if (beat && counter.run == 0 && counter.beat == 0) out_a.Reset();
  if (out_a.Tick(beat)) ClockOut(0);
  if (beatcount::BarsOut(counter, events, out_b)) ClockOut(1);
}

FLASHMEM void BeatCount::View() {
  // top row: the time signature
  gfxPos(1, 13);
  gfxStartCursor();
  gfxPrint(beats);
  gfxEndCursor(cursor == BEATS);
  gfxPrint("/");
  gfxStartCursor();
  gfxPrint(beatcount::kNote[note_idx]);
  gfxEndCursor(cursor == NOTE);

  Painter p{this};
  // phrase boxes, right of the time signature; the current one blinks
  beatcount::DrawPhrases(p, 36, 13, counter.run, phrase_bars, counter.started, CursorBlink());

  if (cursor >= OUT_A) {
    DrawSettings();
    return;
  }
  SetLabel(cursor == BEATS ? "Beats/bar" : "Note value");
  beatcount::DrawBeats(p, 23, counter.beats, counter.started ? counter.beat : -1, counter.pulse > 0);
  beatcount::DrawCounter(p, 43, counter.bar + 1, counter.beat + 1, counter.Quarter() + 1, counter.beats);
}

// Page 2: the outputs, the phrase length and the count mode
FLASHMEM void BeatCount::DrawSettings() {
  gfxPrint(1, 24, "Out A");
  gfxPos(43, 24);
  gfxStartCursor();
  const int steps = beatcount::RateSteps(rate);
  gfxPrint(steps > 1 ? "/" : "x");
  gfxPrint(steps > 0 ? steps : -steps);
  gfxEndCursor(cursor == OUT_A);

  gfxPrint(1, 34, "Out B");
  gfxPos(43, 34);
  gfxStartCursor();
  gfxPrint("/");
  gfxPrint(out_b);
  gfxEndCursor(cursor == OUT_B);

  gfxPrint(1, 44, "Phrase");
  gfxPos(43, 44);
  gfxStartCursor();
  gfxPrint(phrase_bars);
  gfxEndCursor(cursor == PHRASE);

  gfxPrint(1, 54, "Count");
  gfxPos(43, 54);
  gfxStartCursor();
  gfxPrint(phrase ? "Phr" : "End");
  gfxEndCursor(cursor == COUNT_MODE);

  SetLabel(cursor == OUT_A ? "Beat rate" : cursor == OUT_B ? "Bars/trig"
         : cursor == PHRASE ? "Bars/phr" : "End/4 phr");
}

// Aux button: restart the count on the next clock
FLASHMEM void BeatCount::AuxButton() {
  counter.Arm();
  CancelEdit();
}

FLASHMEM void BeatCount::OnEncoderMove(int direction) {
  if (!EditMode()) {
    MoveCursor(cursor, direction, CURSOR_LAST);
    return;
  }
  switch (cursor) {
    case BEATS:
      beats = constrain(beats + direction, 1, beatcount::kMaxBeats);
      break;
    case NOTE:
      note_idx = constrain(note_idx + direction, 0, beatcount::kNoteCount - 1);
      break;
    case OUT_A:
      rate = beatcount::StepRate(rate, direction);
      break;
    case OUT_B:
      out_b = constrain(out_b + direction, 1, beatcount::kOutBMax);
      break;
    case PHRASE:
      phrase_bars = constrain(phrase_bars + direction, 1, beatcount::kPhraseBarsMax);
      break;
    case COUNT_MODE:
      phrase = direction > 0;
      break;
  }
  ApplySettings();
}

FLASHMEM uint64_t BeatCount::OnDataRequest() {
  uint64_t data = 0;
  Pack(data, PackLocation {0, 4}, beats - 1);
  Pack(data, PackLocation {4, 2}, note_idx);
  // bits 9..12 and 14..17 held the output settings of earlier versions
  Pack(data, PackLocation {13, 1}, phrase);
  // bits 18..20: Out B of the previous version, kept for a downgrade
  Pack(data, PackLocation {18, 3}, beatcount::SaveLegacyOutB(out_b));
  Pack(data, PackLocation {21, 5}, beatcount::SaveRate(rate));
  Pack(data, PackLocation {26, 6}, beatcount::SaveOutB(out_b));
  Pack(data, PackLocation {32, 5}, beatcount::SavePhrase(phrase_bars));
  return data;
}

FLASHMEM void BeatCount::OnDataReceive(uint64_t data) {
  beats = Unpack(data, PackLocation {0, 4}) + 1;
  note_idx = constrain((int)Unpack(data, PackLocation {4, 2}), 0, beatcount::kNoteCount - 1);
  phrase = Unpack(data, PackLocation {13, 1});
  rate = beatcount::LoadRate(Unpack(data, PackLocation {21, 5}));
  out_b = beatcount::LoadOutB(Unpack(data, PackLocation {26, 6}), Unpack(data, PackLocation {18, 3}));
  phrase_bars = beatcount::LoadPhrase(Unpack(data, PackLocation {32, 5}));
  counter.Arm();
  ApplySettings();
}

FLASHMEM void BeatCount::SetHelp() {
  //                    "-------" <-- Label size guide
  help[HELP_DIGITAL1] = "Clock";
  help[HELP_DIGITAL2] = "Reset";
  help[HELP_CV1]      = "";
  help[HELP_CV2]      = "";
  help[HELP_OUT1]     = "Beat";  // divided / multiplied
  help[HELP_OUT2]     = "Bars";
  help[HELP_EXTRA1]   = "Aux: restart count";
  help[HELP_EXTRA2]   = "Pg2:outs,phrase,count";
  //                    "---------------------" <-- Extra text size guide
}

FLASHMEM void BeatCount::ApplySettings() {
  out_a.Set(beatcount::RateSteps(rate));
  counter.SetBeats(beats);
  counter.SetMaxBars(phrase ? beatcount::PhraseCycleBars(phrase_bars) : beatcount::kMaxBars);
}
