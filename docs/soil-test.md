# In-engine dirt test

Hardware: RTX 3090, i9-10900K, 32GB RAM. UE 5.9.0, Development editor build, offscreen, no scene rendering.

## Step a: particles and grid only (2026-12-25)

A 2 x 2 x 1.2 m block (75,000 particles, 8 cm cells) collapses for 4 seconds.

| Friction angle | Pile angle | Peak | Mean speed at end | Particles lost |
|---|---|---|---|---|
| 20° | 14.8° | 0.65 m | 0.0001 m/s | 0 |
| 40° | 28.5° | 0.92 m | 0.0017 m/s | 0 |

Piles come to rest, and more friction gives a steeper pile. Angles sit below the friction angle because the block falls and spreads instead of being poured slowly. This has not been compared with measured soil.

Median packing inside the pile matches the starting value. That is a coarse check (whole particles per cell), not proof of the 2% volume target.

### Speed

The same 12.8 m³ of moving soil at each cell size. Time is per 1/60 s of simulation, measured as wall time with the GPU drained, so it includes submission cost.

| Cell | Particles | Steps per 1/60 s | Time per 1/60 s | Share of real time |
|---|---|---|---|---|
| 10 cm | 102,400 | 15 | 4.3 ms | 26% |
| 8 cm | 198,400 | 19 | 9.9 ms | 60% |
| 5 cm | 819,200 | 30 | 49.7 ms | 298% |

At 30 fps each rendered frame covers two of these intervals, so 12.8 m³ at 8 cm costs about 20 ms against a 12 ms budget. If cost scales with particle count, the budget allows roughly 7-8 m³ of moving soil at 8 cm. 5 cm is out of reach at this volume.

Soil stiffness is 1 MPa, softer than real ground, to allow longer steps.

## Still to test

- b. Moving bucket, leaks and force readback
- c. Heightfield and hand-off, with exact volume accounting
- d. Speed with a Lumen scene rendering on the same GPU

## Rerun

Close the editor, then run the `VizDig.Soil` automation tests with `UnrealEditor-Cmd.exe`. Lines starting with `SOIL` in the log hold the results.
