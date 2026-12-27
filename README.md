![VizDig key art: an orange and white excavator lifting a full bucket at sunset](docs/images/banner.jpg)

# VizDig

**Created by Tyler Esselstrom**

An excavator and dirt simulator in Unreal Engine 5.9. Dig a pit to grade, pile the dirt beside it, and see how close you got.


https://github.com/user-attachments/assets/e5eda4d4-0bfe-485f-946d-0610e8db507f


![In the game: piling dirt beside the cut, with the grade map and cycle times on screen](docs/images/digging.jpg)

- The dirt is red Beaumont clay, the stiff clay under Houston, Texas. Its weight and friction come from [Texas highway lab tests](docs/machine.md#the-dirt).
- It is about 950,000 particles in the trench and 2.2 million in the bigger pits, simulated live on the GPU by a solver written for this project.
- The excavator is a 36-tonne machine driven by its cylinders and pumps. Dig too hard and the arm stalls or the tracks lift.
- The tracks sink into loose dirt and pack it down.
- Grade is scanned as you dig. The standard job allows 3 cm, about a tenth of a foot.
- There are five levels. Level 1 is a trench one bucket wide. The rest are wider pits, where you have to move the machine.
- You can fail: burst a cylinder, crack the frame, hit something or run out of time. The rules come from Caterpillar's operator's manual.
- The engine, hydraulics, tracks and dirt are real recordings, driven by what the machine is doing.
- A simulated lidar on the cab maps the ground, noise and blind spots included.

It's real-time and physically based. The dirt has been [compared with published lab experiments](docs/soil-test.md#against-real-experiments-and-texas-clay-2026-12-27): columns of dry sand spread about as far as measured, except short ones. It hasn't been validated against a real machine or real clay in the ground.

## How it's built

| | |
|---|---|
| Engine | Unreal Engine 5.9, C++ |
| Dirt | Our own GPU solver plugin in HLSL compute shaders, using the material point method |
| Machine | Cylinders and pumps in C++, checked against published specs |
| Site | Unreal PCG, lit with Lumen |
| Lidar | 128 simulated beams, made from Unreal scene captures |

The solver recently got two to three times faster. The time is for 1/60 s of dirt moving on an RTX 3090:

| Cell size | Particles | Before | Now |
|---|---|---|---|
| 10 cm | 102,400 | 4.8 ms | 2.1 ms |
| 5 cm | 819,200 | 48.4 ms | 15.8 ms |

That made room for finer dirt: the game went from 10 cm cells to 7.5 cm. [How the dirt works, and why it runs live](docs/how-it-works.md)

## How well does it dig?

A script runs the standard job through the same levers you use. The pit is 5.6 x 4 m and 30 cm deep. This is one run, from before the dirt got finer:

| | |
|---|---|
| Score | 69.7 out of 100 |
| Area within 3 cm | 55%. Passing takes 60%, so it just misses |
| RMS grade error | 5.4 cm |
| Dug more than 15 cm past the lines | 0.11 m³, out of a 6.7 m³ pit |
| Dirt moved | 12.8 t in 28 buckets |
| Time | 9 min 0 s |

## How close is the machine?

| | VizDig | Published |
|---|---|---|
| Bucket breakout force (tuned to match) | 209 kN | 210 kN, Cat 336 |
| Stick digging force | 165 kN | 144 to 185 kN, Cat 336 |
| Boom, ground to full height | 3.5 s | 3.3 to 4.1 s, Komatsu PC350-7 |
| Rated lift over the front, 7.5 m out | 10,750 kg | 10,750 to 10,950 kg, Cat 336 |

[All the numbers, where they came from, and which are estimates](docs/machine.md)

## What it can't do yet

- Soil cells are 7.5 cm, so the teeth don't leave separate grooves.
- The soil squashes more than real ground does. That's what lets it run live.
- Only dirt in the pit gives way under the tracks.
- The machine can lean, but it can't roll over.
- Loading a truck works, but it is off for now. `VizDig.Truck 1` in the console brings it back, on a fixed path.

## Run it

You need Windows, Unreal Engine 5.9, Visual Studio 2022 and [Git LFS](https://git-lfs.com). I've only run it on an RTX 3090.

1. Clone the repo with Git LFS installed.
2. Open `VizDig.uproject` and let it build.
3. Open `Content/VizDig/Machine/L_MachinePreview` and press Play.

Use an Xbox controller if you have one. Esc or Menu pauses and shows the [controls](docs/controls.md).

## Credits

**Created by:** Tyler Esselstrom.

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
