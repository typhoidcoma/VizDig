# In-engine dirt test

Oldest first. Each section was true on its date, and later ones replace earlier figures. The latest results are at the [bottom](#trench-walls-and-the-scripted-level-1-2026-12-27).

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
- The stick and tracks pass through soil. (The bucket's teeth and real wall thickness came later, see below.)
- Payload counts soil inside the bucket up to the level of its rim, not the heap above. (Fixed later, see the last section.)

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
- In the normal dig the payload falls from 1.9 t to 1.5 t during the lift and swing. Traced and fixed in the next section.

## Loading a truck (2026-12-25)

The solver now handles two steel containers: the digging bucket and a truck bed. The bed physically holds the soil and weighs it.

| Check | Result |
|---|---|
| Soil dropped into a raised bed, parked 20 degrees off the grid | 3,584 kg |
| Weighed in the bed after 6 s | 3,584 kg, no particles outside |
| Weight vs. force read back | 35,159 N vs. 35,199 N |
| Scripted dig, one cycle in the editor | 1.84 t dug, 1.76 t after the swing, 1.58 t in the truck |
| Frame rate at 1920 x 1080 in `-game` mode | about 53 fps, 18.4 ms of GPU time (truck then parked 75 cm further out) |

### Soil creeping out of a still bucket, found and fixed

A full bucket held perfectly still and level lost about 4% in 10 s. The over-packing correction was misjudging the space next to steel, so it kept pushing soil that was already at rest. The correction now allows much more near steel when soil is not sliding past it. The same bucket now loses nothing in 10 s, level or tipped 14 degrees, and a test guards it.

The trade-off is slightly tighter packing. These replace the figures in the sections above:

| Check | Before | After |
|---|---|---|
| Excavator bucket, soil after a 4 s hold | 2,162 kg | 2,362 kg |
| Excavator bucket, load change over the last second | 0.8% | 0.1% |
| Box bucket fill (test fails above 1.1) | 0.91 | 1.07 |

Limits at this stage (the next section replaces the truck):

- About 0.2 t per cycle still misses the truck, mostly spilled as the bucket starts to tip.
- The scripted dig repeats the same cut, so its second bucket holds only about 0.6 t.
- The truck is parked. It does not drive, tip its bed or sag under load.
- Only the bed holds soil. Spilled soil passes through the wheels and cab.
- The weight in the bed counts soil up to its rim, not a heap above it. (Fixed later, see the last section.)

## Hauling and tipping (2026-12-25)

The truck is now a hauler model with a sloped bed. It drives 9 m, tips out its load and comes back. Figures are from one scripted run at 1920 x 1080 in `-game` mode.

| Check | Result |
|---|---|
| First bucket | 1.85 t dug, 1.59 t in the truck |
| Second bucket | 1.18 t dug, 1.08 t in the truck |
| Truck before and after tipping | 2,665 kg, then 0 kg |
| Third bucket, after the truck returns | 1.46 t |
| Frame rate | about 66 fps, 14.6 ms of GPU time |

The frame rate was about 53 fps before, with half the soil area. The truck model changed at the same time as the solver, so the gain is not split between them.

Peak soil force was 467 kN, as the third bucket struck the bottom of the hole at full boom speed. The boom stalled, then the cut carried on. That peak has not been checked against real figures.

Limits:

- Later buckets are lighter because the scripted dig repeats nearly the same cut.
- The truck does not steer, sag, or slow down under load, and it does not stop for the arm.
- Only the bed holds soil. The wheels and cab pass through it.
- The T key and gamepad button that send the truck use the same call as the demo, but have not been tried by hand.

## On the job site (2026-12-25)

| Check | Result |
|---|---|
| Sites tested for a flat work area, clear swing and truck lane, no overlapping props, a trailer, and a road no steeper than 10% | 400 of 400 pass |
| Same seed built again, in the editor and in `-game` | Identical layout and dressing |
| Frame rate at 1920 x 1080 in `-game` mode, digging and loading | about 58 fps, 16.7 ms of GPU time |

The site costs about 2 ms of GPU time per frame over the empty checkerboard.

Limits:

- The live soil still sits on perfectly flat ground. The banks and spoil piles are scenery and can't be dug.
- Tires and tracks leave no marks, and nothing raises dust yet.
- The ground has no collision.

## Grading a job (2026-12-25)

| Check | Result |
|---|---|
| Untouched ground scans flat | 0.76 cm RMS |
| Scanned hole against the soil that left it | 1.741 m³ against 1.734 m³ (0.4%) |
| Known dig: cut, fill, error, over-dig, area limits, slope | Exact |
| Scripted job, 30 cm deep, three buckets, 92 s including the truck's trip | 2.3 cm RMS, 86% within ±3 cm, 0.02 m³ over-dug, 1.8 t moved |
| Same job in repeated runs | 84 to 86% within ±3 cm |
| Frame rate at 1920 x 1080 in `-game` mode, with the display and overlay | 55 to 58 fps, 16.7 ms of GPU time |

Limits:

- Only soil in the pit is scanned. Dirt spilled on the ground around it is not scored.
- The scan has about 1.5 cm of cell-to-cell noise on disturbed soil, which is half the tolerance.
- Disturbed soil keeps settling a little. While the machine waited for the truck, the score drifted from 71% to 65% and RMS error from 3.5 to 3.7 cm.
- Heights are of soil at its original density, so loosened dirt reads slightly lower than it looks.
- The truck's load is counted up to the rim of its bed. (Fixed later, see the last section.)
- Buckets are light, 20% full on average, because level passes shave thin layers.
- The J, G and R keys have not been tried by hand.

## A bigger pit with sleeping soil (2026-12-25)

The pit holds 794,880 particles. Soil that isn't moving, or near moving steel, is skipped.

| Check | Result |
|---|---|
| 499,200 particles at rest, all simulated | 16.0 ms of GPU time per frame |
| The same soil asleep | 0.42 ms, and nothing moves |
| Ground under a finished dig, one minute after unloading | Rises 0.63 cm and stays packed (1.28 cm and looser with sleeping off) |
| Scripted job, 2.8 x 4.6 m and 40 cm deep, 13 buckets, 405 s with three truck trips | 2.9 cm RMS, 81% within ±3 cm, 0.04 m³ over-dug, 11.1 t moved, score 87 |
| Frame rate at 1920 x 1080 in `-game` mode over that job, in 5-second averages | 94 fps typical, 67 fps lowest |
| Grade assist in real soil, with simulated keys pushing for 55 cm | 0.03 m³ over-dug past the 40 cm target. The deepest spots, about 20 of 1,300 cells, were 6 to 13 cm too deep |

Limits:

- The scripted job was run once with these settings. An earlier run got stuck on the pit's side wall and dug far too deep, which is why the pit now has more room on that side.
- Soil slower than 0.1 m/s falls asleep, so very slow creep is lost.

## Driving along a longer dig (2026-12-25)

The pit holds 933,120 particles.

| Check | Result |
|---|---|
| Scripted job, 5.6 x 4 m and 30 cm deep, two positions, 14 buckets, 432 s with three truck trips | 2.6 cm RMS, 84% within ±3 cm, 0.08 m³ over-dug, 12.1 t moved, score 87 |
| Frame rate at 1920 x 1080 in `-game` mode over that job, in 5-second averages | 91 fps typical, 65 fps lowest |
| First 100 s of that job again, with track marks and dust added | 87.1 fps average against 87.9 without, 65 fps lowest in both |
| Simulated keys: drive, turn, restart | Work |
| Simulated keys: drive with the bucket buried, at a dug edge, and into the truck's lane | Stopped each time, and could back away from the edge |

Limits:

- The scripted job was run once with this layout.
- No person has driven it yet, and the gamepad is untested.

## Realistic machine and loam (2026-12-25)

Machine speeds and dirt now follow published figures. See [machine.md](machine.md).

| Check | Result |
|---|---|
| Undisturbed 1 m block of loam, 4 s | Stands, 0.98 m tall |
| The same block, already broken up | Slumps to 0.71 m, at about 26° |
| Broken soil dropped 0.8 m, with and without swell | Takes up 1.22 times the space (set to 1.23) |
| How level the bucket runs on a scripted pull | Within about 1.5 cm once in the cut. Before, it sagged up to 6 cm at the end |
| Scripted job, 17 buckets, 590 s with two truck trips | 3.0 cm RMS, 78% within ±3 cm, 0.15 m³ over-dug, 12.3 t moved, score 84 |
| Frame rate over that job, in 5-second averages | 86 fps typical, 57 fps lowest (was 91 and 65) |
| Teeth pushed too deep | Stalls at 105 to 180 kN, after a 426 kN jolt on contact, then lifts out with 2.7 t |
| Every Xbox control, with simulated input | Works |

- The script just misses the 80% goal now. Three runs with small changes to its settings gave 76 to 80%. Loosened dirt left at the edges is the main cause.
- Its work cycle is about 30 s. It takes thin layers, so the bucket is about a third full on average.
- When a bucket is nearly empty, the cycle timer misses the dump, and counts the next wait for the truck as digging. It happened once in that job.
- Nobody has used a real controller on it yet.

## Teeth, still ground and a truck that holds its load (2026-12-26)

| Check | Result |
|---|---|
| Raking the ground with only the teeth | 3.5 kN, against 0.15 kN without teeth. Breaks the ground in their path, not beside or below |
| Full-depth cut | 7.6 kN at first, then 9.8 kN on average. The textbook wedge formula gives 5.0 kN, and leaves out filling the bucket and drag |
| Full bucket held 10 s, tipped 43 and 57 degrees | Loses nothing |
| Ground shaking 0.25 s after the bucket stops | 0.6 mm/s, against 47 mm/s before |
| Overfilled truck bed, 25 s, driven 3 m partway | 14.5 t stays. The load's middle height goes from 0.59 to 0.59 m |
| Scripted job, 14 buckets, 639 s, truck never full | 3.3 cm RMS, 73% within ±3 cm, 0.15 m³ over-dug, 8.5 t moved, score 79 |
| Buckets on that job | 1.05 t on average, 1.94 t at most |
| Frame rate over that job, in 5-second averages | 71 fps typical, 48 fps lowest (was 86 and 57) |

### Ground that shook like jello, found and fixed

Undug soil is elastic and had nothing to stop it ringing. Motion in soil that is nearly at rest now dies out in a few hundredths of a second. Soil that is really falling or sliding is untouched.

### A truck that dribbled forever, found and fixed

Once the bed held about 6 t, dirt crept off the tail at about 20 kg/s and never stopped. The bed's walls are 12.5 cm thick in the solver, and grid points in their outer half only stopped soil coming from outside. Soil inside pressed into the wall there, and moving those grains back out packed the load tighter without its strain noticing. The over-packing correction then pushed it apart again, forever. Those points now hold both sides.

A first fix only told the correction to ignore soil at rest. Nothing spilled in a 25 s test, but over minutes the load crushed to a third of its height, and in the game 5 t burst out at once. The test now checks how high and how tightly the load is packed, not just how much is left.

Limits:

- Cells are 10 cm, so teeth don't leave separate grooves.
- The forces are checked against a formula, not a real machine.
- Clods are drawn a few centimeters in from steel walls, so they don't show through. This changes only the picture.
- The script misses the 80% goal. Most of the miss is at the far edge and the near corner of the dig.

## Heaps, weighed and at rest (2026-12-26)

Two new checks, and one new test, `VizDig.Soil.HeapedBucketStopsSpilling`: loose dirt is poured over a bucket until it runs off, then the bucket is held still.

| Measure | Before | After |
|---|---|---|
| Heaped bucket held level, lost from second 11 to 25 | 199 kg | 26 kg |
| The same, tipped 14 degrees toward the lip | 379 kg | 32 kg |
| Digging bucket, force it feels against the weight it carries | 2.4% low | 0.3% low |
| Heaped bed, counted against weighed | Not checked | 14,557 and 14,556 kg |

In the game, a full bucket held for 11 s lost 4 kg, where it had lost 58 kg.

Ground against truck, over one full scripted dig: the pit lost 13.5 t and the truck hauled 14.1 t. The difference is most likely loose dirt left on the floor, which takes up more room than packed ground. About 4 t of it slid in from outside the target.

Limits:

- A heap still creeps a little, up to about 2 kg/s.
- Loads tipped onto a full bed lose 100 to 280 kg over the side. The script always dumps in the same spot.

## Harder pits and random starts (2026-12-27)

The script, one run each. Levels 2 to 5 are random pit 3.

| Pit | Score | In tolerance | RMS | Time | Buckets | Worst wear | Before |
|---|---|---|---|---|---|---|---|
| Standard, 30 cm deep | 76.1 | 63% within ±3 cm | 3.8 cm | 522 s | 11 | 0 | 76.8 |
| Level 2, 25 cm deep, driven in from a random start | 79.1 | 75% within ±4 cm | 3.5 cm | 322 s | 6 | 0 | 80.1, started in place |
| Level 3, 35 cm deep, 1% slope | 70.9 | 53% within ±3 cm | 4.2 cm | 481 s | 9 | 0 | 70.2 |
| Level 4, 50 cm deep, 2% slope | 73.8 | 62% within ±3 cm | 3.4 cm | 936 s | 23 | 0 | Boom cylinder burst |
| Level 5, 50 cm deep, 6% slope | 59.1 | 39% within ±2.5 cm | 5.4 cm | 1,405 s | 56 | 0 | Boom cylinder burst |

Random starts: the script drove in from 12 of them, across all five levels. Ten parked the first time. The other two swung the tail into the truck, because the script turned around beside it. It now turns where the tail has room, and both parked within 5 cm. Two of the ten were driven again after that change, and parked.

Limits:

- Every level misses the 80% goal. Most of the miss on the deep pits is dirt left high at the far end of each cut.
- The script took longer than the target time on levels 2, 4 and 5. On level 2, 32 s of that was the drive in.

## Against real experiments, and Texas clay (2026-12-27)

A new test, `VizDig.Soil.ColumnsCollapseAsMeasured`, lets columns of dry soil collapse in a channel and compares them with published lab experiments. Runout is how far the front slides, in column widths. The soil's settings come from the experiments and were not tuned to fit.

| Column, height to width | Sand runout, measured | Before | Now | Rods runout, measured | Before | Now | Rods height left, measured | Before | Now |
|---|---|---|---|---|---|---|---|---|---|
| 0.5 | 0.60 | 0.30 | 0.40 | 1.67 | 0.50 | 0.60 | 1.00 | 0.97 | 0.97 |
| 1 | 1.20 | 0.70 | 1.00 | 3.25 | 1.20 | 1.50 | 0.70 | 0.88 | 0.77 |
| 1.5 | 1.80 | 1.10 | 1.70 | 5.11 | 1.90 | 2.50 | 0.54 | 0.66 | 0.56 |
| 3 | 3.95 | 2.40 | 3.70 | 8.47 | 4.60 | 6.20 | 0.34 | 0.43 | 0.36 |
| 4 | 4.79 | 3.30 | 5.20 | 10.45 | 6.40 | 8.70 | 0.28 | 0.35 | 0.30 |

Runout is to the last grain still touching the rest. The front that is at least one grain thick is up to 1.9 widths shorter.

**What was wrong.** Friction was the same whichever way soil was squeezed. The formula was fitted to soil squeezed evenly from all sides. Under a wide bucket or in a long bank, soil can't move sideways, and there the 35° dirt held like 55° dirt. It now uses Mohr-Coulomb friction, which gives the right angle in both cases and is what digging textbooks use.

**What is still off.** Short columns and slippery soil stop too early, because their front is thinner than a cell. With 5 cm cells, sand at 0.5, 1 and 3 ran 17% short, 4% far and 19% far. Rods stayed 55%, 40% and 3% short. Turning off sleep or damping, or making the soil ten times stiffer, changed the runout by at most 0.5 widths and mostly by 0.1 or less, so those shortcuts are not the cause.

The dirt is now red Beaumont clay from the Houston area in place of loam. [machine.md](machine.md) has the numbers and sources.

| Check | Result |
|---|---|
| Digging force, 25 cm deep, first 25 cm of the cut | 12.3 kN. The textbook wedge gives 10.9 kN |
| The same at 13 kPa and 50 kPa cohesion, the last with ground twice as stiff | 9.2 against 6.6 kN, and 21.0 against 19.8 kN |
| Full bucket held for 10 s | Loses nothing |
| Overfull bucket, lost from second 11 to 25 | 18 kg of 4.3 t held level, 32 kg of 4.5 t tipped toward the lip |

The grip that keeps resting dirt from creeping on steel went from 0.6 to 0.7 of its weight, the tangent of 35°. At 0.6 the overfull bucket leaked just over the test's limit.

### Dirt against steel, and floating pieces

A new test, `VizDig.Soil.DirtSlidesOffSteel`, slides a layer of loose dirt down a tilted steel box and drops single grains through the bucket.

| Tilt | Speeds up by | Expected with friction 0.4 |
|---|---|---|
| 10° | 0.0 m/s² | 0.0 |
| 20° | 0.3 | 0.0 |
| 30° | 1.2 | 1.5 |
| 40° | 2.8 | 3.3 |
| 50° | 4.5 | 5.0 |

So the bucket's friction does what it is set to, within about 0.5 m/s². The setting itself, 0.4, is an estimate for clay on worn steel.

Pieces that seemed to float had three causes, all fixed:

- Single grains slowed down in the air near steel. They now fall freely until they land. Readings where a lone grain wasn't falling freely dropped from 211 of 3,399 to under 2%, all within 7 cm of steel.
- Each grain is drawn as three chips, spread out to fill a pile. At a loose edge they looked separate. A grain with little around it is now drawn as one clod.
- The grade colors were painted on dirt in the bucket too. Now only the ground gets them.

Sources: aluminium rods from [Nguyen, Bui and Fukagawa](https://arxiv.org/abs/1512.05180), 48 collapses. Sand from Lube and others (2005), as quoted by [Dunatunga and Kamrin](https://arxiv.org/abs/1411.5447). The idea to run these came from [DigitalTwin Technology's tests of Newton](https://github.com/dtt-github/construction-site-simulation/blob/main/phase2/RESULTS.md).

## Sorted particles (2026-12-27)

The speed test from the top of this page, before and after sorting particles and adding them up in groups:

| Cell | Particles | Before | Now |
|---|---|---|---|
| 10 cm | 102,400 | 4.8 ms | 2.1 ms |
| 8 cm | 198,400 | 9.7 ms | 3.1 ms |
| 5 cm | 819,200 | 48.4 ms | 15.8 ms |

In the game, playing in the editor on an RTX 3090:

| Check | Before | Now |
|---|---|---|
| Big pit, deep dig, GPU time per frame | 36 to 39 ms | 11 to 13 ms |
| Of that, particles to grid and back | 26 to 29 ms | 2 to 3 ms |
| 499,200 particles at rest, all simulated | 16.0 ms | 5.3 ms |

The game rows gain twice: a shorter frame also needs fewer solver steps, and fewer particles were awake.

All 17 soil tests and 19 game tests pass. Measurements match the earlier ones to within rounding. For example, the excavator bucket still carries 2,344 kg.

## 7.5 cm cells (2026-12-27)

The game now uses 7.5 cm cells. All 17 soil tests and 19 game tests pass.

| Check | 10 cm | 7.5 cm | Reference |
|---|---|---|---|
| Digging force, 25 cm deep, first 25 cm of the cut | 14.2 kN | 12.9 kN | 10.9 kN, textbook wedge |
| Untouched ground scans flat | 0.76 cm RMS | 0.62 cm RMS | 0 |
| Fewest particles in a cell, ground just uncovered | 5 of 8 | 8 of 8 | 8 |
| Excavator bucket, load after the dig | 2,344 kg | 2,283 kg | |
| Sand column, 1 to 1, runout | 1.00 | 1.08 | 1.20 |
| Sand column, 3 to 1, runout | 3.70 | 4.00 | 3.95 |
| Sand column, 4 to 1, runout | 5.10 | 5.46 | 4.79 |

Both columns use the new test layout, so the 10 cm digging force differs from the 12.3 kN above. Tall sand columns now run further past the measurement than before, 14% too far.

Frame rates in the editor on an RTX 3090:

| | 10 cm | 7.5 cm |
|---|---|---|
| Level 1, scripted dig | 69 to 73 fps | 69 to 78 fps |
| Big pit, scripted dig | not measured | 63 to 77 fps |
| Big pit, deep dig | 64 to 74 fps | 42 to 61 fps |

The 7.5 cm numbers include letting undug ground sleep while it only shakes. The 10 cm ones don't.

## Dirt between the teeth (2026-12-27)

Loose dirt is poured over the lip and teeth of a bucket held still for five seconds. This is what is left hanging between the teeth, where there is no steel:

| Bucket pitch | Before | After |
|---|---|---|
| 0° | 14.4 kg | 4.0 kg |
| -20° | 46.0 kg | 6.6 kg |
| -43° | 0.3 kg | 0.1 kg |

What is left sits within a cell of the lip, which is as close as the grid can place an edge. From one cell out it is under 1 kg. The new test allows 2 kg there. All soil and game tests pass, see below.

## Trench walls and the scripted level 1 (2026-12-27)

Undug dirt at the edge of the simulated box is now joined to the ground around it, and the script keeps the whole bucket inside the lines. See [decisions](decisions.md).

A new test works the bucket for 8 s in an open trench without touching the sides. The first 15 cm of wall moves 1.1 mm with the bucket hovering, 1.4 mm with it jabbing the floor and 2.3 mm with it stirring loose dirt. The limit is 10 mm. All 43 tests pass, 20 for the soil and 23 for the rest of the game, last run on 2026-12-28.

The scripted dig on level 1, four runs of the same version:

| Run | Score | Within 5 cm | RMS | Outside the lines | Time |
|---|---|---|---|---|---|
| 1 | 84.9 | 77% | 5.6 cm | 0.21 m³ | 307 s |
| 2 | 85.1 | 78% | 5.6 cm | about 0.2 m³ | 304 s |
| 3 | 84.4 | 77% | 5.5 cm | about 0.2 m³ | 304 s |
| 4 | 84.7 | 77% | 5.7 cm | 0.21 m³ | 307 s |

- The version before scored 75.3 in one run, with 62% within 5 cm.
- What it misses is mostly the last 45 cm at the near end, the last 20 cm at the far end and one side edge.
- A fifth run, with the changes made for levels 2 to 5, scored 85.9: 79% within 5 cm, 5.2 cm RMS, 0.23 m³ outside the lines, 312 s.
- Its buckets were 24% full on average. The script makes many light trips.
- The cab lidar judged that same trench badly: 42% within 5 cm, and 44 cm RMS from the true ground. Half its cells were within 4.9 cm, so some are very wrong.
- Levels 2 to 5 are below.

### Levels 2 to 5

One run each, on random pit 3. "First" is the script that scored 85 on level 1. "Now" also backs up on the wide pits, so the bucket can hang straight down along the far wall.

| Level | Score, first | Score now | Within tolerance | RMS, first | RMS now | Time |
|---|---|---|---|---|---|---|
| 2, 25 cm deep | 73.7 | 75.5 | 73% within 4 cm | 5.7 cm | 4.9 cm | 320 s |
| 3, 35 cm deep, 1% slope | 75.4 | 76.1 | 67% within 3 cm | 4.7 cm | 4.2 cm | 552 s |
| 4, 50 cm deep, 2% slope | 65.8 | 67.3 | 55% within 3 cm | 6.5 cm | 4.3 cm | 912 s |
| 5, 50 cm deep, 6% slope | 61.1 | 62.9 | 45% within 2.5 cm | 7.6 cm | 4.8 cm | 1,151 s |

- Passing takes 60% within tolerance, so the script passes levels 1 to 3 and misses 4 and 5.
- The score gains are small enough to be partly luck. The drop in RMS error is the same on every level.
- The first 45 cm at the near end stays 5 to 15 cm high on every level.
- Near the far wall the bucket has to tilt, so it rakes and leaves a few centimeters of loose dirt. On level 5 that is more than the tolerance.
- Levels 2 and 4 scored 79 to 80 and 74 with the older script and 10 cm cells. Finer dirt and staying inside the lines both changed since, so the cause isn't separated.

### Digging by sensors

Level 1, one run for each set of sensor errors. The score uses the true ground. "Map" is how far the machine's own map was from it at the end, inside the target.

| Goes by | Errors | Score | Within 5 cm | RMS | Outside the lines | Time | Map, RMS |
|---|---|---|---|---|---|---|---|
| Exact ground | none | 87.3 | 82% | 4.6 cm | 0.26 m³ | 325 s | |
| Cab and boom lidar | 1 | 83.4 | 79% | 4.8 cm | 0.38 m³ | 377 s | 5.1 cm |
| Cab and boom lidar | 2 | 84.5 | 78% | 4.8 cm | 0.30 m³ | 341 s | 4.8 cm |
| Cab and boom lidar | 3 | 83.4 | 79% | 5.1 cm | 0.39 m³ | 368 s | 5.7 cm |
| Two roof lidars | 1 | 79.2 | 69% | 6.4 cm | 0.32 m³ | 359 s | 8.5 cm |
| Two roof lidars | 2 | 79.2 | 79% | 4.4 cm | 0.63 m³ | 426 s | 8.3 cm |
| Two roof lidars | 3 | 82.8 | 75% | 5.4 cm | 0.34 m³ | 348 s | 7.5 cm |
| One roof lidar | 1 | 62.7 | 51% | 7.6 cm | 0.68 m³ | 460 s | 12.6 cm |
| One roof lidar | 2 | 55.5 | 39% | 8.9 cm | 0.75 m³ | 462 s | 11.7 cm |
| One roof lidar | 3 | 77.7 | 65% | 6.6 cm | 0.29 m³ | 351 s | 8.1 cm |

- All but the first also use the bucket's path where no lidar sees.
- With one roof lidar, two of the three runs miss the 60% needed to pass.
- Three runs a setup is few. The gap to one lidar is large. The gap between the two layouts with two lidars is smaller, but the boom one scored higher with every set of errors.
- Only level 1 has been tried this way.

## Rerun

Close the editor, then run the `VizDig.Soil`, `VizDig.Machine`, `VizDig.Grade`, `VizDig.Lidar` and `VizDig.Site` automation tests with `UnrealEditor-Cmd.exe`. Lines starting with `SOIL` in the log hold the soil results.
