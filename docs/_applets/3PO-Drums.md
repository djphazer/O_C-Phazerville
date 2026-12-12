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
* Length 1-32
* Ties (T): a slid step holds its gate into the next step as in TB-3PO, so that next hit gets no new trigger and a slide after a rest forces one. Off = plain density-based triggers.

Both voices come from the same seed but use independent random streams.
