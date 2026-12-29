![VizDig key art: an orange and white excavator lifting a full bucket at sunset](docs/images/banner.jpg)

# VizDig

**Created by Tyler Esselstrom**

An excavator and dirt simulator in Unreal Engine 5.9. Dig a pit to grade, pile the dirt beside it, and see how close you got.

**[Download and play](https://github.com/typhoidcoma/VizDig/releases/latest)** (Windows, 430 MB). It needs a strong DirectX 12 graphics card, and has only been tested on an RTX 3090.





https://github.com/user-attachments/assets/c2db809d-fd3d-478f-9cd1-4cb24c0fe736





![In the game: the last passes of a trench dug by lidar, 82% on grade, with the lidar view and cycle times on screen](docs/images/digging.jpg)

The dirt is a real simulation, and it pushes back. Bucket loads, stalled cylinders and lifted tracks are driven by the physics, and the machine is calibrated to published specs.

## Technical features

**Dirt**
- A GPU soil solver written for this project: MLS-MPM in HLSL compute shaders
- About 950,000 particles on level 1, and 2.2 million on levels 2 to 5. Most are at rest. Typically 100,000 to 200,000 are being simulated at once while digging
- Red Beaumont clay, the stiff clay under Houston, with weight and friction from [Texas highway lab tests](docs/machine.md#the-dirt)
- Undug clay stands in a bank. Digging breaks it for good, it swells to 1.22 times the size, and packs down again under a load
- Forces go both ways: the bucket moves the dirt, and the dirt can stall the arm
- Loose dirt runs out between the bucket teeth, spills off a full bucket and piles up
- Resting dirt sleeps and empty space is skipped, which is what lets it run live

![Solver view: 2.2 million particles, nearly all gray and asleep. The dirt around the bucket and under the tracks is awake](docs/images/solver-view.jpg)

*What the solver is working on. Gray is asleep and skipped. Blue is awake and still, through green to yellow at 3 m/s.*

![Dug clay heaped in the bucket](docs/images/dirt.jpg)

**Machine**
- A 36-tonne excavator driven by oil: shared pump flow, valves, relief pressure, and force from cylinder size
- It leans, slides and lifts its own tracks when you push too hard
- Tracks sink into loose dirt and pack it down, using the Soil Contact Model
- Joints wear, cylinders burst and the frame cracks. The rules for failing come from Caterpillar's operator's manual
- Optional grade assist that holds the bucket to the target surface, off by default

**Sensing and scoring**
- The ground is scanned as you dig, for a live cut and fill map, RMS error and volumes
- Two 128-beam lidars with range noise and blind spots, one on the cab roof and one under the boom. They feed one map, and a live view shows which one saw what
- The scripted dig can go by its sensors instead of the exact ground: lidar, bucket tracking, and position, tilt and swing sensors that are each a little off. The score always uses the true ground
- A run can be saved for other tools: lidar points, camera pictures with depth and labels, the machine's true and measured position, and the true and sensed ground. A [short Python script](Tools/read_recording.py) reads it
- Every bucket weighed and every cycle timed, with a JSON report for each job
- Five levels with random pits and starts, from a trench one bucket wide to sloped pits where you have to move the machine

![One moment of a recording: camera picture, depth, a label for every pixel, and the points from both lidars](docs/images/sensors.jpg)

*One moment of a recorded run.*

![Sensed ground, true ground and the difference between them, near the end of a trench dug by lidar](docs/images/sensed-ground.jpg)

*The ground as the sensors have it, against the true ground, in the same run. It scored 86 out of 100.*

**Testing**
- 43 automated tests cover the soil, the machine, the sensors and the scoring
- A script digs whole jobs through the same levers you use
- The dirt is [compared with published lab experiments](docs/soil-test.md#against-real-experiments-and-texas-clay-2026-12-27)

**Scenes and pipeline**
- One seed number builds the whole job site through Unreal PCG: ground, road, banks, ruts, yard, about 25,000 rocks and plants, soil color and sun angle. The same seed always gives the same site
- A test generates 400 sites and checks that each has flat ground to dig, a clear swing circle and nothing overlapping
- Pits and starting spots can be random, or picked by number to set up the same job again
- Each JSON report holds the seed, soil, target, scores, every load cycle and the final ground, so runs can be compared or scored again without the simulator
- Most site props are built by [Blender Python scripts](SourceAssets/site) at real-world scale. Every outside asset is [logged with its source and license](docs/provenance.md)

**Light and sound**
- Lit with Lumen, under a photographed sky
- Engine, hydraulics, tracks and dirt are real recordings, driven by what the machine is doing

It's real-time and physically based. In the lab comparison, columns of dry sand spread about as far as measured, except short and very tall ones. Columns of smooth metal rods stopped short, by more than half in the low ones. [The numbers](docs/soil-test.md#against-real-experiments-and-texas-clay-2026-12-27). It hasn't been validated against a real machine or real clay in the ground.

## How it's built

| | |
|---|---|
| Engine | Unreal Engine 5.9, C++ |
| Dirt | A GPU solver plugin written for this project in HLSL compute shaders, using the material point method |
| Machine | Cylinders and pumps in C++, checked against published specs |
| Site | Unreal PCG, lit with Lumen |
| Lidar | Two units with 128 simulated beams each, made from Unreal scene captures |

The solver recently got two to three times faster. The time is for 1/60 s of dirt moving on an RTX 3090:

| Cell size | Particles | Before | Now |
|---|---|---|---|
| 10 cm | 102,400 | 4.8 ms | 2.1 ms |
| 5 cm | 819,200 | 48.4 ms | 15.8 ms |

That made room for finer dirt: the game went from 10 cm cells to 7.5 cm. [How the dirt works, and why it runs live](docs/how-it-works.md)

## How well does it dig?

A script digs level 1 through the same levers you use: a trench 3 x 1.5 m and 1.15 m deep. Over five runs:

| | Median | Range |
|---|---|---|
| Score, out of 100 | 84.9 | 84.4 to 85.9 |
| Area within 5 cm (passing takes 60%) | 77% | 77 to 79% |
| RMS grade error | 5.6 cm | 5.2 to 5.7 cm |
| Dug outside the lines (the limit is 1.2 m³) | 0.22 m³ | 0.21 to 0.23 m³ |
| Dirt moved | 10.8 t | 10.7 to 11.2 t |
| Buckets | 17 | 16 to 18 |
| Time | 5 min 7 s | 5 min 4 s to 5 min 12 s |

Four runs used the script just before its last change. The one with the current script scored 85.9.

Earlier versions of this table showed a different job, a wide, shallow pit scored at 3 cm, where the script got 55%. Level 1 has used 5 cm since the levels were added, and it tightens to 2.5 cm by level 5. The pass mark was 80% until the script kept missing it. It is now 60% on every level.

In one run each, it also passes levels 2 and 3, with 75.5 and 76.1. It misses levels 4 and 5, where the pits are deeper and the tolerance is tighter: 55% and 45% on grade. [All the runs](docs/soil-test.md#levels-2-to-5)

### Digging by its sensors

The runs above know the exact ground, which no real machine does. Here the same script goes by lidar, the bucket's path and a measured position. Three runs each, with three different sets of sensor errors, always scored against the true ground:

| What the script goes by | Median score | Range | Area within 5 cm |
|---|---|---|---|
| Exact ground (one run) | 87.3 | | 82% |
| Lidar on the cab roof and under the boom | 83.4 | 83.4 to 84.5 | 78 to 79% |
| Two lidars on the cab roof | 79.2 | 79.2 to 82.8 | 69 to 79% |
| One lidar on the cab roof | 62.7 | 55.5 to 77.7 | 39 to 65% |

From the roof, the trench's near edge hides part of the floor. The one under the boom looks down into it.

To see it, pause the game and pick "Watch it dig by lidar". One more run, started that way, scored 82.3. "Watch the script" digs the same trench knowing the exact ground. [More on the sensors](docs/how-it-works.md#the-sensors)

## How close is the machine?

| | VizDig | Published |
|---|---|---|
| Bucket breakout force (tuned to match) | 209 kN | 210 kN, Cat 336 |
| Stick digging force | 165 kN | 144 to 185 kN, Cat 336 |
| Boom, ground to full height | 3.5 s | 3.3 to 4.1 s, Komatsu PC350-7 |
| Rated lift over the front, 7.5 m out (balance set to match) | 10,750 kg | 10,750 to 10,950 kg, Cat 336 |

The boom's cylinders were also resized to use as much oil as Cat's, which sets how fast it moves.

[All the numbers, where they came from, and which are estimates](docs/machine.md)

## What it can't do yet

- Soil cells are 7.5 cm, so the teeth don't leave separate grooves.
- The soil squashes more than real ground does. That's what lets it run live.
- The lidars still judge a trench too harshly. On level 1 their map shows 68 to 70% on grade, where the true ground has 78 to 79%.
- The sensors haven't been checked against real ones.
- Only dirt in the pit gives way under the tracks.
- The machine can lean, but it can't roll over.
- Loading a truck works, but it is off for now. `VizDig.Truck 1` in the console brings it back, on a fixed path.

## Build it yourself

To just play, use the [download](https://github.com/typhoidcoma/VizDig/releases/latest). To build it, you need Windows, Unreal Engine 5.9, Visual Studio 2022 and [Git LFS](https://git-lfs.com). I've only run it on an RTX 3090.

1. Clone the repo with Git LFS installed.
2. Open `VizDig.uproject` and let it build.
3. Open `Content/VizDig/Machine/L_MachinePreview` and press Play.

Use an Xbox controller if you have one. Esc or Menu pauses and shows the [controls](docs/controls.md).

## Credits

**Created by:** Tyler Esselstrom.

Built with [Claude Code](https://claude.com/claude-code) as a coding assistant. Direction, design decisions and testing by Tyler Esselstrom.

**Models**
- [Excavator (CAT)](https://sketchfab.com/3d-models/excavator-cat-5f195244108c46e495a1e78040f02f7e) by sarvesh903, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), repainted
- [Pete- Driving Articulated Dump Truck](https://sketchfab.com/3d-models/79edce3312424b5995d6a674f9bbd7b6) by TG13730, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), repainted, rescaled, driver and badges removed

**Textures, plants, props and sky:** [Poly Haven](https://polyhaven.com), CC0. [Every item and artist](docs/provenance.md#models-textures-and-fonts)

**Sounds:** recorded by 15 people on [Freesound](https://freesound.org), CC0. [Every recording and who made it](docs/provenance.md#sounds)

**Font:** [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono), SIL OFL 1.1

**Soil and track methods**
- [Hu et al. 2018](https://doi.org/10.1145/3197517.3201293), the MLS-MPM particle method
- [Klár et al. 2016](https://doi.org/10.1145/2897824.2925906), sand friction for particles
- [Krenn and Hirzinger 2009](https://elib.dlr.de/60535/), the Soil Contact Model, as also used in [Project Chrono](https://api.projectchrono.org/vehicle_terrain.html)
- M. G. Bekker, *Introduction to Terrain-Vehicle Systems*, 1969, how far tracks sink

**Code:** the soil solver was written for this project from those papers. The one borrowed function is the [lowbias32](https://github.com/skeeto/hash-prospector) hash by Chris Wellons, public domain.

**Machine data:** Caterpillar, Komatsu and Hitachi documents, [listed here](docs/machine.md#sources). VizDig isn't affiliated with any of them.

More: [how it works](docs/how-it-works.md), [design decisions](docs/decisions.md), [soil tests](docs/soil-test.md), [full credits](docs/provenance.md)
