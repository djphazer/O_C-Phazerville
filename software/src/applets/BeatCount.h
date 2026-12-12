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
// Pulses on the clock input (trigger 1 by default) are counted directly, at the
// clock PPQN set in Clock Setup. Without them, the counter follows the internal
// clock while it runs (24 PPQN). Start/stop of the internal clock, the first
// pulse after a pause and a clock timeout all go back to 1:1:1.
// Reset on trigger 2 by default.
// Page 1 (cursor on the time signature): the counter. Page 2 (cursor further
// right): the two outputs and the count mode (endless, or phrase: 1..32 bars,
// then 1 again). Each output is either RST, a trigger when the count starts
// again at 1:1:1 (first clock after a reset, a stop or power-up), or the beat
// clock, multiplied or divided (/16 ... x8, independent of the time signature).
// Defaults: Out A x1, Out B RST.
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
static constexpr int kPhraseBars = 8;     // one phrase indicator per 8 bars
static constexpr int kPhrases = 4;        // 4 phrases = 32 bars, then it starts over
static constexpr int kMaxBars = 992;      // endless count wraps to 1 after this (fits 3 digits)
static constexpr int kPhraseCycleBars = kPhraseBars * kPhrases;  // phrase count: 1..32, then 1 again
static constexpr uint32_t kResetWindow = 83;  // ticks (~5 ms): a reset this late still counts the last clock as the downbeat
static constexpr uint32_t kPulseTicks = 1700; // ~100 ms flash of the current beat
// No clock for this long counts as a stop: back to 1:1. At least 2 s, or four
// times the last clock interval for slow clocks.
static constexpr uint32_t kMinStopTicks = 33333;

static_assert(kMaxBars % kPhraseCycleBars == 0, "endless count must wrap on a phrase boundary");
static_assert(kMaxBars <= 999, "bar field has 3 digits");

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
  EVENT_CLOCK = 4,  // every counted clock pulse
  EVENT_RESTART = 8, // the count starts again at 1:1:1
};

// Beat clock output: the beat multiplied or divided, independent of the time
// signature shown on the display.
static constexpr int8_t kOutRatio[] = { 8, 6, 4, 3, 2, 1, -2, -3, -4, -6, -8, -16 }; // >0: xN, <0: /N
static constexpr int kOutRatioCount = sizeof(kOutRatio) / sizeof(kOutRatio[0]);
static constexpr int kOutRatioX1 = 5;  // index of x1
static_assert(kOutRatio[kOutRatioX1] == 1, "kOutRatioX1 must point at x1");

// Output setting: an index into kOutRatio, or kOutRst. In the UI the choices
// run RST, /16, /8 ... x1 ... x8: turning right goes faster.
static constexpr int kOutRst = kOutRatioCount;
static constexpr int kOutChoices = kOutRatioCount + 1;
constexpr int OutPosition(int out) { return out == kOutRst ? 0 : kOutRatioCount - out; }
constexpr int StepOut(int out, int direction) {
  int pos = OutPosition(out) + direction;
  pos = pos < 0 ? 0 : (pos > kOutChoices - 1 ? kOutChoices - 1 : pos);
  return pos == 0 ? kOutRst : kOutRatioCount - pos;
}
// Stored settings (4 bits each). Out A keeps the kOutRatio index of earlier
// versions; Out B stores 0 for its default RST.
constexpr int SaveOutB(int out) { return out == kOutRst ? 0 : out + 1; }
constexpr int LoadOut(int stored, bool out_b) {
  if (out_b) return stored == 0 ? kOutRst : (stored - 1 < kOutRatioCount ? stored - 1 : kOutRst);
  return stored <= kOutRst ? stored : kOutRatioX1;
}

struct Counter {
  int beats = 4;          // numerator
  int pulses_per_beat = 1;
  int max_bars = kMaxBars; // kMaxBars (endless) or kPhraseCycleBars

  int bar = 0;            // 0-based
  int beat = 0;           // 0-based
  int sub = 0;            // pulse within the beat
  bool started = false;   // has seen a clock since the last reset
  bool armed = true;      // next clock is the downbeat
  uint32_t ticks_since_clock = 0xFFFFFFFF;
  uint32_t pulse = 0;     // flash countdown for the current beat
  uint32_t interval = 0;  // ticks between the last two clocks
  uint32_t total_beats = 0; // beats since the last reset/start, for output division

  constexpr void Arm() { armed = true; }

  // Transport stopped: show 1:1 again, the next clock is the downbeat.
  constexpr void Stop() {
    bar = beat = sub = 0;
    started = false;
    armed = true;
    pulse = 0;
    interval = 0;
    total_beats = 0;
    ticks_since_clock = 0xFFFFFFFF;
  }

  // quarter of the current beat, 0..3 (the third field, as on the Temps Utile).
  // With fewer than 4 clocks per beat it is interpolated from the clock interval.
  constexpr int Quarter() const {
    if (!started) return 0;
    uint32_t q4 = sub * 4u;
    if (pulses_per_beat < 4 && interval)  // late clock: wait on the last quarter
      q4 += ticks_since_clock < interval ? ticks_since_clock * 4u / interval : 3;
    const int q = q4 / pulses_per_beat;
    return q > 3 ? 3 : q;
  }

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
        const bool already = bar == 0 && beat == 0 && sub == 0;
        Downbeat();
        if (!already) events |= EVENT_BAR | EVENT_BEAT | EVENT_RESTART;
      } else {
        armed = true;
      }
    }

    if (clock) {
      events |= EVENT_CLOCK;
      if (started && ticks_since_clock != 0xFFFFFFFF) interval = ticks_since_clock;
      ticks_since_clock = 0;
      if (armed || !started) {
        Downbeat();
        events |= EVENT_BAR | EVENT_BEAT | EVENT_RESTART;
      } else if (++sub >= pulses_per_beat) {
        sub = 0;
        ++total_beats;
        events |= EVENT_BEAT;
        pulse = kPulseTicks;
        if (++beat >= beats) {
          beat = 0;
          events |= EVENT_BAR;
          if (++bar >= max_bars) bar = 0;
        }
      }
    }
    return events;
  }

private:
  constexpr void Downbeat() {
    armed = false;
    started = true;
    bar = beat = sub = 0;
    total_beats = 0;
    pulse = kPulseTicks;
  }
};

// The beat clock setting reduced to one cheap test for the ISR, worked out
// whenever the setting or the clock resolution changes.
// Multiplying counts clock pulses inside the beat, so it needs a clock at least
// as fine as the factor (e.g. x4 needs 4 pulses per beat); a coarser clock gives
// the closest possible rate. Dividing counts beats since the last reset/start.
// RST fires when the count starts again.
struct OutRule {
  enum Kind : uint8_t { PULSES, BEATS, RESTART };
  uint8_t kind = BEATS;
  uint8_t n = 1;

  static constexpr OutRule From(int ratio_idx, int pulses_per_beat) {
    OutRule r;
    if (ratio_idx == kOutRst) { r.kind = RESTART; return r; }
    if (ratio_idx < 0 || ratio_idx >= kOutRatioCount) ratio_idx = kOutRatioX1;
    const int ratio = kOutRatio[ratio_idx];
    if (ratio > 0) {
      const int step = pulses_per_beat / ratio;
      r.kind = PULSES;
      r.n = step < 1 ? 1 : (step > 255 ? 255 : step);
    } else {
      r.kind = BEATS;
      r.n = -ratio;
    }
    return r;
  }

  constexpr bool Fire(const Counter &c, uint8_t events) const {
    if (kind == RESTART) return events & EVENT_RESTART;
    if (kind == PULSES) return (events & EVENT_CLOCK) && c.sub % n == 0;
    return (events & EVENT_BEAT) && c.total_beats % n == 0;
  }

  constexpr bool operator!=(const OutRule &o) const { return kind != o.kind || n != o.n; }
};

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

// Phrase indicator for phrase mixing: one small box per 8 bars, 32 bars in
// all. Finished phrases are filled, the current one blinks, later ones are
// empty. Area: x .. x + 26, y .. y + 6
static constexpr int kPhraseBoxW = 6, kPhraseBoxH = 7;

template <typename G>
BEATCOUNT_UI void DrawPhrases(G &g, int x, int y, int bar, bool started, bool blink_on) {
  const int w = kPhraseBoxW, h = kPhraseBoxH, gap = 1;
  const int current = started ? (bar / kPhraseBars) % kPhrases : -1;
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
// beat/bar events of the next clock (or reset), without EVENT_CLOCK and EVENT_RESTART
constexpr uint8_t kBeatBar = EVENT_BEAT | EVENT_BAR;
constexpr uint8_t NextClock(Counter c) { return c.Tick(true, false) & kBeatBar; }
constexpr bool RestartsOnNextClock(Counter c) { return c.Tick(true, false) & EVENT_RESTART; }
constexpr Counter Reset(Counter c) { c.Tick(false, true); return c; }
constexpr uint8_t ResetEvents(Counter c) { return c.Tick(false, true) & kBeatBar; }
constexpr bool RestartsOnReset(Counter c) { return c.Tick(false, true) & EVENT_RESTART; }
constexpr Counter ShrinkBeats(Counter c, int beats) { c.SetBeats(beats); return c; }
constexpr Counter Stopped(Counter c) { c.Stop(); return c; }
constexpr bool At(const Counter &c, int bar, int beat) { return c.started && c.bar == bar && c.beat == beat; }
constexpr int Fires(Counter c, OutRule r, int clocks) {
  int n = 0;
  while (clocks-- > 0) { if (r.Fire(c, c.Tick(true, false))) ++n; c = Idle(c, 20); }
  return n;
}
constexpr int RatioIndex(int ratio) {
  for (int i = 0; i < kOutRatioCount; ++i) if (kOutRatio[i] == ratio) return i;
  return -1;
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
static_assert([] { Counter c = Clocks(k44, 3); return c.Tick(true, true) & kBeatBar; }() == (EVENT_BAR | EVENT_BEAT),
              "reset and clock together: that clock is the downbeat");
// reset ~2.4 ms after the clock of 1:3: that clock was the downbeat
constexpr Counter kLate = Idle(Clocks(k44, 3, 0), 40);
static_assert(ResetEvents(kLate) == (EVENT_BAR | EVENT_BEAT) && At(Reset(kLate), 0, 0), "reset just after a clock moves it to 1:1");
static_assert(At(Clocks(Reset(kLate), 1), 0, 1), "... and counts on from there");
static_assert(ResetEvents(Idle(Clocks(k44, 1, 0), 10)) == EVENT_NONE, "late reset on the downbeat: no second trigger");
static_assert(ResetEvents(Idle(Clocks(k44, 3, 0), kResetWindow + 1)) == EVENT_NONE, "too late a reset waits for the next clock");

// bar wrap and count modes
static_assert(At(Clocks(Make(1), kMaxBars + 1, 0), 0, 0), "endless count wraps to 1 after kMaxBars");
static_assert(At(Clocks(Make(4, 1, kPhraseCycleBars), 32 * 4, 0), 31, 3), "phrase count: 32:4 ...");
static_assert(At(Clocks(Make(4, 1, kPhraseCycleBars), 32 * 4 + 1, 0), 0, 0), "... then 1:1 again");

// time signature changes
static_assert(ShrinkBeats(Clocks(Make(7), 7), 3).beat == 2, "shorter bar: clamp to its last beat");
static_assert(At(Clocks(ShrinkBeats(Clocks(Make(7), 7), 3), 1), 1, 0), "... and the next clock starts the next bar");
// clock resolution changes (Clock Setup PPQN, or internal <-> external clock)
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
// 1 PPQN: interpolated from the clock interval (1000 ticks here)
constexpr Counter kSlow = Clocks(Make(4), 1, 999);
static_assert(Clocks(kSlow, 1, 0).Quarter() == 0, "1 PPQN: quarter 1 right after the clock");
static_assert(Clocks(kSlow, 1, 260).Quarter() == 1, "1 PPQN: quarter 2 after a quarter of the interval");
static_assert(Clocks(kSlow, 1, 760).Quarter() == 3, "1 PPQN: quarter 4 late in the beat");
static_assert(Clocks(kSlow, 1, 5000).Quarter() == 3, "late clock: wait on the last quarter");

// beat clock output: 4/4 at 24 PPQN, 4 beats
static_assert(Fires(Make(4, 24), OutRule::From(RatioIndex(4), 24), 96) == 16, "x4: sixteenths");
static_assert(Fires(Make(4, 24), OutRule::From(RatioIndex(3), 24), 96) == 12, "x3: eighth triplets");
static_assert(Fires(Make(4, 24), OutRule::From(kOutRatioX1, 24), 96) == 4, "x1: quarters");
static_assert(Fires(Make(4, 1), OutRule::From(RatioIndex(4), 1), 8) == 8, "x4 on 1 PPQN: every pulse");
static_assert(Fires(Make(4, 1), OutRule::From(RatioIndex(-3), 1), 12) == 4, "/3 runs across bar lines");
// /2 at 2 pulses per beat
constexpr bool FiresOnNextClock(Counter c) { return OutRule::From(RatioIndex(-2), 2).Fire(c, c.Tick(true, false)); }
static_assert(!FiresOnNextClock(Clocks(Make(4, 2), 2)), "/2: beat 2 doesn't fire");
static_assert(FiresOnNextClock(Clocks(Make(4, 2), 4)), "/2: beat 3 does");
static_assert(FiresOnNextClock(Idle(Reset(Clocks(Make(4, 2), 3)), 500)), "/2: a reset on beat 2 starts the division again on the downbeat");
static_assert(OutRule::From(-1, 24).kind == OutRule::PULSES && OutRule::From(-1, 24).n == 24, "bad index: x1");

// RST: a trigger only when the count starts again at 1:1:1
static_assert(RestartsOnNextClock(k44), "RST: first clock after power-up");
static_assert(!RestartsOnNextClock(Clocks(k44, 1)) && !RestartsOnNextClock(Clocks(k44, 4)), "RST: not on later beats and bars");
static_assert(!RestartsOnNextClock(Clocks(Make(1, 1, kPhraseCycleBars), kPhraseCycleBars, 0)), "RST: not when the phrase count wraps");
static_assert(RestartsOnNextClock(Idle(Reset(Clocks(k44, 2)), 500)), "RST: first clock after a reset");
static_assert(RestartsOnNextClock(NearStop(Clocks(k44, 3), 0)), "RST: first clock after a stop");
static_assert(RestartsOnNextClock(Stopped(Clocks(k44, 3))), "RST: first clock after the transport stops");
static_assert(RestartsOnReset(kLate), "RST: reset just after a clock");
static_assert(!RestartsOnReset(Idle(Clocks(k44, 1, 0), 10)), "RST: late reset on the downbeat, no second trigger");
static_assert(Fires(Make(4, 24), OutRule::From(kOutRst, 24), 96 * 3) == 1, "RST: once over three bars");

// output choices: RST, /16 ... x8, turning right goes faster
static_assert(StepOut(kOutRatioX1, 1) == RatioIndex(2) && StepOut(kOutRatioX1, -1) == RatioIndex(-2), "x1 sits between /2 and x2");
static_assert(StepOut(RatioIndex(-16), -1) == kOutRst && StepOut(kOutRst, -1) == kOutRst, "RST is the leftmost choice");
static_assert(StepOut(kOutRst, 1) == RatioIndex(-16), "... next to /16");
static_assert(StepOut(RatioIndex(8), 1) == RatioIndex(8), "x8 is the rightmost choice");
constexpr bool OutStorage() {
  for (int out = 0; out < kOutChoices; ++out) {
    if (LoadOut(out, false) != out || LoadOut(SaveOutB(out), true) != out) return false;
    if (out > 15 || SaveOutB(out) > 15) return false;
  }
  return true;
}
static_assert(OutStorage(), "both outputs are saved and loaded in 4 bits");
static_assert(LoadOut(0, true) == kOutRst, "Out B in a preset of an earlier version: RST");

// phrase boxes: count the filled ones
struct Recorder {
  int filled = 0;
  constexpr void Rect(int, int, int w, int h) { if (w == kPhraseBoxW && h == kPhraseBoxH) ++filled; }
};
constexpr int FilledPhrases(int bar, bool started, bool blink_on) {
  Recorder r;
  DrawPhrases(r, 0, 0, bar, started, blink_on);
  return r.filled;
}
static_assert(FilledPhrases(0, true, false) == 0 && FilledPhrases(0, true, true) == 1, "bar 1: first box blinks");
static_assert(FilledPhrases(8, true, false) == 1, "bar 9: first box done");
static_assert(FilledPhrases(31, true, false) == 3, "bar 32: three done, fourth blinks");
static_assert(FilledPhrases(32, true, false) == 0, "bar 33: starts over");
static_assert(FilledPhrases(5, false, true) == 0, "stopped: all empty");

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

class BeatCount : public HemisphereApplet {
public:
  enum Cursor {
    BEATS,      // page 1: time signature
    NOTE,
    OUT_A,      // page 2: outputs
    OUT_B,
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
  int out[2] = { beatcount::kOutRatioX1, beatcount::kOutRst }; // kOutRatio index or kOutRst
  bool phrase = false;   // count 1..32 bars, then 1 again
  // clock resolution and output rules for external clock [0] and internal clock [1]
  struct Timing { int ppb = 1; beatcount::OutRule rule[2]; };
  Timing timing[2];
  int applied_ppqn = -1;  // clock PPQN the timing was worked out for
  uint8_t last_state = 0;
  bool last_gate = false;
  uint32_t ext_idle = beatcount::kMinStopTicks + 1;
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
  // default inputs: trigger 1 = clock, trigger 2 = reset (changeable on the config page)
  HS::trigmap[io_offset].SetGateInput(0);
  HS::trigmap[io_offset + 1].SetGateInput(1);
  out[0] = beatcount::kOutRatioX1;
  out[1] = beatcount::kOutRst;
  phrase = false;
  counter = beatcount::Counter();
  ApplySettings();
}

FLASHMEM void BeatCount::Controller() {
  // pulses on the clock input win; the internal clock only counts when they
  // have been missing for a while (edge detected here, so a clock multiplier
  // on the channel can't hide the input)
  const bool gate = HS::trigmap[io_offset].Gate();
  const bool ext = gate && !last_gate;
  last_gate = gate;
  if (ext) ext_idle = 0;
  else if (ext_idle <= beatcount::kMinStopTicks) ++ext_idle;
  const bool running = HS::clock_m.IsRunning();
  const bool internal = running && ext_idle > beatcount::kMinStopTicks;

  // internal clock started/stopped or switched source: back to 1:1:1,
  // the next clock is the downbeat
  const uint8_t state = running | (internal << 1);
  if (state != last_state) {
    last_state = state;
    counter.Stop();
  }
  // the clock PPQN can change at any time (Clock Setup, or a preset whose
  // clock data is loaded after the applets): follow it here, not in View()
  if (HS::clock_m.GetClockPPQN() != applied_ppqn) ApplySettings();
  const Timing &t = timing[internal];
  if (counter.pulses_per_beat != t.ppb) counter.SetPulsesPerBeat(t.ppb);

  const bool clock = internal ? HS::clock_m.Tock(ClockManager::MIDI_CLOCK) : ext;
  const uint8_t events = counter.Tick(clock, Clock(1));
  if (events) {
    if (t.rule[0].Fire(counter, events)) ClockOut(0);
    if (t.rule[1].Fire(counter, events)) ClockOut(1);
  }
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
  // phrase boxes, right of the time signature; the current one blinks at ~2 Hz
  const bool blink_on = (HS::get_tick() / (HEMISPHERE_CLOCK_TICKS * 250)) & 1;
  beatcount::DrawPhrases(p, 36, 13, counter.bar, counter.started, blink_on);

  if (cursor >= OUT_A) {
    DrawSettings();
    return;
  }
  SetLabel(cursor == BEATS ? "Beats/bar" : "Note value");
  beatcount::DrawBeats(p, 23, counter.beats, counter.started ? counter.beat : -1, counter.pulse > 0);
  beatcount::DrawCounter(p, 43, counter.bar + 1, counter.beat + 1, counter.Quarter() + 1, counter.beats);
}

// Page 2: the output and count settings, with the running count as text below
FLASHMEM void BeatCount::DrawSettings() {
  for (int ch = 0; ch < 2; ++ch) {
    const int y = 24 + ch * 10;
    gfxPrint(1, y, ch ? "Out B" : "Out A");
    gfxPos(43, y);
    gfxStartCursor();
    if (out[ch] == beatcount::kOutRst) {
      gfxPrint("RST");
    } else {
      const int ratio = beatcount::kOutRatio[out[ch]];
      gfxPrint(ratio > 0 ? "x" : "/");
      gfxPrint(ratio > 0 ? ratio : -ratio);
    }
    gfxEndCursor(cursor == OUT_A + ch);
  }

  gfxPrint(1, 44, "Count");
  gfxPos(43, 44);
  gfxStartCursor();
  gfxPrint(phrase ? "Phr" : "End");
  gfxEndCursor(cursor == COUNT_MODE);
  SetLabel(cursor == COUNT_MODE ? "End/32 bar" : "RST/rate");

  gfxPos(1, 55);
  gfxPrint(counter.bar + 1);
  gfxPrint(":");
  gfxPrint(counter.beat + 1);
  gfxPrint(":");
  gfxPrint(counter.Quarter() + 1);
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
    case OUT_B:
      // RST, /16 ... x8: turning right = faster
      out[cursor - OUT_A] = beatcount::StepOut(out[cursor - OUT_A], direction);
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
  Pack(data, PackLocation {9, 4}, out[0]);
  Pack(data, PackLocation {13, 1}, phrase);
  Pack(data, PackLocation {14, 4}, beatcount::SaveOutB(out[1]));
  return data;
}

FLASHMEM void BeatCount::OnDataReceive(uint64_t data) {
  beats = Unpack(data, PackLocation {0, 4}) + 1;
  note_idx = constrain((int)Unpack(data, PackLocation {4, 2}), 0, beatcount::kNoteCount - 1);
  out[0] = beatcount::LoadOut(Unpack(data, PackLocation {9, 4}), false);
  phrase = Unpack(data, PackLocation {13, 1});
  out[1] = beatcount::LoadOut(Unpack(data, PackLocation {14, 4}), true);
  counter.Arm();
  ApplySettings();
}

FLASHMEM void BeatCount::SetHelp() {
  //                    "-------" <-- Label size guide
  help[HELP_DIGITAL1] = "Clock";
  help[HELP_DIGITAL2] = "Reset";
  help[HELP_CV1]      = "";
  help[HELP_CV2]      = "";
  help[HELP_OUT1]     = "Clk/RST";
  help[HELP_OUT2]     = "Clk/RST";
  help[HELP_EXTRA1]   = "Aux: restart count";
  help[HELP_EXTRA2]   = "Page 2: outs, count";
  //                    "---------------------" <-- Extra text size guide
}

// Clock resolution: the clock PPQN set in Clock Setup for the clock input,
// 24 PPQN for the internal clock.
FLASHMEM void BeatCount::ApplySettings() {
  const int note = beatcount::kNote[note_idx];
  const int ext_ppqn = HS::clock_m.GetClockPPQN();
  applied_ppqn = ext_ppqn;
  const int ppb[2] = {
    beatcount::PulsesPerBeat(ext_ppqn > 0 ? ext_ppqn : 1, note),
    beatcount::PulsesPerBeat(MIDI_OUT_PPQN, note),
  };
  for (int i = 0; i < 2; ++i) {
    timing[i].ppb = ppb[i];
    for (int ch = 0; ch < 2; ++ch) {
      const beatcount::OutRule rule = beatcount::OutRule::From(out[ch], ppb[i]);
      if (timing[i].rule[ch] != rule) timing[i].rule[ch] = rule;
    }
  }
  counter.SetBeats(beats);
  counter.max_bars = phrase ? beatcount::kPhraseCycleBars : beatcount::kMaxBars;
  if (counter.bar >= counter.max_bars) counter.bar %= counter.max_bars;
}
