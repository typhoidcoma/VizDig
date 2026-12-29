# How it works

The tech behind VizDig, in plain words. The full reasoning is in [decisions.md](decisions.md), and the test results are in [soil-test.md](soil-test.md).

## The stack

| Part | Built with |
|---|---|
| Dirt | A GPU solver written for this project, as a UE 5.9 plugin in [`Plugins/VizDigSoil`](../Plugins/VizDigSoil): HLSL compute shaders, scheduled by Unreal's Render Dependency Graph |
| Machine | C++: cylinders, pumps, linkages, balance and wear |
| Tracks on soft ground | The Soil Contact Model, on the CPU |
| Grade and score | C++, from a scan of the simulated dirt |
| Lidar and cameras | Unreal scene captures. The lidar's are turned into beams with noise and blind spots |
| Collision | Unreal's own. It only detects a touch |
| Job site | Unreal's PCG, from one fixed seed |
| Light | Lumen |

## The dirt

The dirt is about 950,000 particles on level 1 and 2.2 million on levels 2 to 5. Most of them are at rest, and typically 100,000 to 200,000 are being simulated at once while digging. The most logged so far is 575,000. Each stands for a small block of clay, 3.75 cm on a side. The method is MLS-MPM, the material point method. Every step does three things:

1. **Particles to grid.** Each particle adds its mass, motion and stress to the 27 grid points around it.
2. **Grid.** Gravity, the bucket, the tracks and the pit walls change how each grid point moves.
3. **Grid to particles.** Each particle picks up its new motion. Then the clay's rules decide whether it holds, slides, tears or packs.

It takes about 19 of these steps for every 1/60 s, because a push can't travel further than a cell in one step.

The clay's rules:

- **Friction.** The harder it is squeezed, the more it resists sliding.
- **Cohesion.** Undug clay sticks together, so a bank can stand up. Digging breaks that bond for good.
- **Swell.** Dug clay takes up 1.22 times the space, and packs down again under a load.

The bucket, truck bed, teeth and tracks are solid shapes in the solver. What the dirt pushes back goes to the cylinders, so digging too deep really stalls the arm.

## How it runs live

- **Resting dirt sleeps.** Only dirt that is moving, or near moving steel, is simulated. Solid ground that only trembles as a push passes through stays asleep too. `VizDig.Soil.View 1` shows it live.
- **Empty space is skipped.** Only blocks of the grid with dirt in them are updated.
- **Particles are sorted, then added up in groups.** Hundreds of particles add to the same grid points, and on a GPU they wait in line to do it. Now neighbors are sorted next to each other once a frame. Groups of up to 64 add up their shares in fast local memory, then write each total once.
- **Only dirt you can see is drawn.** The lumps are built on the GPU, from particles next to open space.

Sorting and grouping came last and made a big difference. This is 12.8 m³ of moving dirt on an RTX 3090:

| Cell size | Particles | Before | Now |
|---|---|---|---|
| 10 cm | 102,400 | 4.8 ms | 2.1 ms |
| 8 cm | 198,400 | 9.7 ms | 3.1 ms |
| 5 cm | 819,200 | 48.4 ms | 15.8 ms |

Time is per 1/60 s of simulation. The game uses 7.5 cm cells, which take 3.7 ms for the same dirt.

It is still the same dirt. The grid adds in whole numbers, so the order doesn't matter and a run should repeat exactly. All the soil tests do except one: dirt falling between the bucket teeth differs a little each time, and the cause isn't known yet. With rounding fixed the same way in both versions, the old and new solver gave identical results, bit for bit, in 26 out of 26 test runs.

## The machine

You move oil, not joints. Each lever opens a valve, the pumps share a limited flow, and cylinder length sets the angle of each joint. Force comes from pressure and cylinder size, checked against published specs in [machine.md](machine.md). Two cylinder bores and the balance point were set to match them.

The body is one solid mass on its tracks. It leans, slides and lifts when you push too hard. Joints wear when they are overloaded, and cylinders burst when they are forced.

## The sensors

The score knows the exact ground. A real machine doesn't, so the scripted dig can also run on what its sensors say:

- **Where the machine is.** Position, tilt, heading, swing and cylinder lengths are measured with small errors. Each run has a fixed offset and some drift, both set by a seed, so a run can be repeated.
- **Where the ground is.** One lidar sits on the cab roof and one under the boom, and both feed one map. Their points are placed using that measured position, so an error in one becomes an error in the other.
- **Where the bucket has been.** Where neither lidar can see, the map uses the path of the bucket's lip until one of them sees the spot again. With the lidar under the boom, that is only about 2% of the trench.

It is the same fixed script either way. It doesn't learn or plan. The sensors haven't been checked against real ones.

| Console setting | What it does |
|---|---|
| `VizDig.Script.Sense` | 0 exact ground (default), 1 lidar, 2 lidar and bucket tracking |
| `VizDig.Lidar` | 0, 1 or 2 (default) lidars |
| `VizDig.Lidar.OnBoom` | 1 puts the second lidar under the boom (default), 0 on the cab roof's other corner. Set it before pressing Play |
| `VizDig.Soil.View` | 1 colors the dirt by what the solver is doing. Gray: asleep. Blue to yellow: awake, from still to 3 m/s |
| `VizDig.Sense.Seed` | Which set of sensor errors |
| `VizDig.Record 1` | Saves the run to `Saved/Recordings`. Set it before pressing Play. A full level 1 dig is about 800 MB |

These work in the editor. The download has no console, but its pause menu has both digs: "Watch the script" uses the exact ground and "Watch it dig by lidar" uses setting 2.

## What is simplified

- The ground is softer than real clay, so the solver can take bigger steps.
- Cells are 7.5 cm, so teeth don't leave separate grooves.
- Rocks are only drawn. They can't stop a tooth.
- Dust, and the fine dirt that runs off a full bucket, are only for looks.
- Tracks are held up by a separate model, because the solver's dirt is too soft for 36 tonnes to stand on.
- Nothing here has been validated against a real dig.
