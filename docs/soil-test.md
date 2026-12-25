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

## Step b: bucket (2026-12-25)

A 0.8 x 1.0 x 0.7 m box bucket (0.56 m³) digs, lifts, holds for 2 s and dumps in a bench of 158,688 particles at 8 cm. The bucket follows a scripted path, so the soil can't slow it yet.

| Check | Result |
|---|---|
| Load change over the last second of the hold | 0.1% |
| Soil carried | 930 kg, 820 kg of it inside the cavity |
| Weight carried vs. force read back | 9,119 N vs. 9,136 N (0.2% apart) |
| Force variation while held | 19 N |
| Bucket fill | 0.92 of its volume |
| Left in the bucket after dumping | 0 kg |
| Time per 1/60 s of simulation | 8.2 ms |

Peak drag while digging was 136 kN. That has not been checked against real digging forces, and it looks high for a bucket this small.

### Over-packing, found and fixed

The first version passed its tests with 1.63 times the soil that fits in the bucket. Particles pushed together at the walls were invisible to the strain tracking. The solver now also uses the density measured on the grid, corrected for the space the walls take up. The test now fails above 1.1. A few single cells still reach about 6 times normal density.

## Live in the scene (2026-12-25)

The same 158,688-particle bench runs live in `L_MachinePreview`, beside the excavator. Each particle is drawn as a small eight-sided clod built on the GPU. Measured with Lumen on, at 1920 x 1080, uncapped, in `-game` mode (Development build). Values are typical 5-second averages after warm-up.

| Dirt | Frame rate | GPU time per frame |
|---|---|---|
| Hidden, not simulated | 147 fps | 6.0 ms |
| Drawn, not moving | 144 fps | 6.2 ms |
| Drawn and simulated | 85 fps | 11.4 ms |

The scene is nearly empty: one machine, a flat floor and sky. Drawing cost was measured with the dirt at rest; any extra cost of drawing moving dirt is counted in the last row. Simulation cost per frame grows as the frame rate drops, because each frame covers more time.

## The excavator's own bucket (2026-12-25)

The box bucket is replaced by the excavator's curved bucket, measured from its mesh (1.85 m³ level full). It digs a 5 x 3.6 x 1.3 m pit with solid ground around it: 187,200 particles at 10 cm cells. The automated test follows a scripted path.

| Check | Result |
|---|---|
| Soil in the bucket after a 4 s hold | 2,162 kg |
| Weight carried vs. force read back | 21,974 N vs. 21,979 N |
| Load change over the last second of the hold | 0.8%, trickling over the lip |
| Left in the bucket after dumping | 0 kg |
| Particles pushed into solid ground | 0 |
| Peak digging force | 61 kN, not checked against real figures |

Live at 1920 x 1080 in `-game` mode, digging with Lumen on: about 52 fps, 18.7 ms of GPU time per frame. Each particle is drawn as three clods. This was measured before the last change to the arm limits, which does not touch the solver.

Limits:

- Cells are 10 cm, coarser than the 8 cm target, to keep the frame rate up with the larger bucket and pit.
- Soil only exists inside a 10 x 16 m area up to 6 m high. The arm stops the bucket at its edges.
- The teeth, stick and tracks pass through soil. Only the bucket shell pushes it.
- The solver's bucket walls are 12.5 cm thick, about twice the visible steel.
- Payload counts soil inside the bucket up to the level of its rim, not the heap above.

An earlier count missed soil touching the steel, about 370 kg here. The box bucket's figures above were taken before that fix.

## The soil pushes back (2026-12-25)

The force on the bucket is worked back to each cylinder and to the swing. The closer a joint gets to its limit, the slower it moves, down to a stall. Measured from a frame-by-frame log at 1920 x 1080 in `-game` mode, one run each.

| Scripted dig | Peak soil force | Hardest-working joint | Result |
|---|---|---|---|
| Normal cut | 99 kN | 83% of its strength | Slows, then finishes the cut with about 1.9 t |
| Teeth pushed to the bottom of the pit | 203 kN | 99.6% of its strength | Boom and stick creep to a stop, then lift free |

Frame rate stays at about 53 fps with 18.5 ms of GPU time.

Soil force reaches the arm a few frames late. Reacting to it at once made the arm surge and stop about three times a second. The arm now follows the load with a 0.15 s delay going up and 0.4 s coming down. In the deep plunge that cut the back-and-forth speed change from 72 to 12 cm/s over 2.2 s. The cost is that the bucket goes in further before it slows, so the peak force is higher (203 kN, up from 142 kN).

Limits:

- Only soil force counts. The arm's own weight does not load the cylinders.
- The tracks never lift or slide, however hard the arm pushes.
- Cylinder sizes, pressure and swing torque are estimates for this class of machine, and the digging forces are not checked against real figures.
- In the normal dig the payload falls from 1.9 t to 1.5 t during the lift and swing. The cause has not been traced in this run.

## Still to test

- c. Heightfield and hand-off, with exact volume accounting
- d. Speed with a full site scene (terrain, truck) rendering on the same GPU

## Rerun

Close the editor, then run the `VizDig.Soil` automation tests with `UnrealEditor-Cmd.exe`. Lines starting with `SOIL` in the log hold the results.
