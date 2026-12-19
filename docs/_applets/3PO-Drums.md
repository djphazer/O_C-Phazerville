---
layout: default
---
# 3PO Drums

Two seeded random trigger lines built from TB-3PO's rhythm rules, meant for fills alongside a steady pattern (e.g. EuclidX).

### I/O

|        | 1/3 | 2/4 |
| ------ | :-: | :-: |
| TRIG   | Clock | Reset / Regenerate |
| CV INs | Density A | Density B |
| OUTs   | Trigger A | Trigger B |

### UI
* Seed lock / hex digits (same as TB-3PO). Aux button on Seed = manual regenerate.
* Density A / B (-7..+7): distance from zero sets hit probability. With a locked seed, raising density only adds hits.
* Length A / Length B, 1-32 each. The two lines can be different lengths, so they drift against each other.
* Seed setting (one control): Locked, or unlocked with a new seed every 1, 2, 4 or 8 loops of the longer line (shown as R1, R2, R4, R8 next to the die icon). Aux on Seed makes a new seed on demand, even when locked.
* Ties (T): a slid step holds its gate into the next step as in TB-3PO, so that next hit gets no new trigger and a slide after a rest forces one. Off = plain density-based triggers.

Both voices come from the same seed but use independent random streams.
