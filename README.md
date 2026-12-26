# VizDig

A real-time excavator and dirt simulation in Unreal Engine 5.9. You dig a pit to grade, load a truck, and get scored on how close you came.

![An excavator with a loaded bucket over an articulated truck, with the grade readouts around it](docs/images/loading.jpg)

The dirt is about 930,000 particles, simulated live on the graphics card by a solver written for this project. The machine is a 36-tonne excavator, driven by its cylinders and pumps. The dirt pushes back: dig too deep and the arm stalls, or the tracks lift.

It is **real-time and physically based**. It has not been validated against a real machine or real soil.

## What it does

- **Dig to grade.** Cut and fill is scanned live against a target surface, flat or sloped. The tolerance is 3 cm (a tenth of a foot) on the standard job, and there are five levels of random pits.
- **Load the truck.** It is spotted on the operator's left, sinks on its springs as it fills, hauls off and comes back. Touching it, or anything else that isn't dirt, fails the job.
- **Cab lidar.** A simulated 128-channel scanner maps the ground, with noise and blind spots. Its map is compared with the true ground, which no real machine has.
- **Reports.** Every job saves a file with accuracy, production, each load cycle and the final ground.
- **A scripted run to beat.** A script digs the standard job through the same levers a person uses. It is not autonomy.

## One scripted run

The standard job is 5.6 x 4 m, cut 30 cm deep.

| | Result |
|---|---|
| Moved | 10.9 bank cubic yards, 13.4 loose (12.9 t) |
| Time | 8 min 37 s, 9 bucket loads |
| Fill factor | 64% on average, with a 2.4 cubic yard bucket |
| Passes per truck | About 9 at that fill, or 6 full buckets, to fill the bed level |
| Within a tenth of a foot | 66% of the area. **The goal is 80%, so the script misses it** |
| RMS grade error | 3.7 cm (0.12 ft) |
| The same, judged by the cab lidar | 48% in tolerance. Its map is off by 4.2 cm RMS |

## What has been checked

| | Ours | Published |
|---|---|---|
| Bucket breakout force (tuned to match) | 209 kN (47,000 lbf) | 210 kN, Cat 336 |
| Stick digging force | 165 kN (37,000 lbf) | 144 to 185 kN, Cat 336 |
| Boom, ground to full height | 3.5 s | 3.3 to 4.1 s, Komatsu PC350-7 |
| Rated lift over the front, 7.5 m out | 11,070 kg | 10,750 to 10,950 kg, Cat 336 |
| Swell | 23% | From Caterpillar's bank and loose weights for loam |

[Every number, its source and what is still an estimate](docs/machine.md). 29 automated tests cover the soil, machine, scoring, lidar and site.

## Known limits

- Soil cells are 10 cm, so the teeth rake the ground but don't leave separate grooves.
- The soil is softer than real ground when squeezed, so that it can run live. Loose dirt doesn't pack down again.
- Digging forces in the soil are checked against a textbook formula, not a measured dig.
- The tracks don't sink in, and the machine can't tip all the way over.
- The lidar has random noise, but no mounting error, dust or vibration.
- The truck drives a fixed path. The swing to it is about 66 degrees, wider than the 45 that loading guides suggest.

## Run it

You need Windows, Unreal Engine 5.9, Visual Studio 2022 and [Git LFS](https://git-lfs.com). It was built and measured on one PC with an RTX 3090, at about 65 to 100 frames per second at 1920 x 1080 while digging.

1. Clone the repo with Git LFS installed.
2. Open `VizDig.uproject` and let it build.
3. Open `Content/VizDig/Machine/L_MachinePreview` and press Play.

An Xbox controller works best. The sticks follow the ISO lever pattern used in most cabs, and the triggers drive the tracks. Esc or Menu pauses and shows every control. [All controls](docs/controls.md).

## More

- [Decisions](docs/decisions.md): what was chosen, why, and what went wrong
- [Soil tests](docs/soil-test.md): measurements and bugs found
- [Credits and licenses](docs/provenance.md): the excavator model is by sarvesh903 and the truck by TG13730, both CC Attribution, repainted. Most textures and props are from Poly Haven (CC0)
