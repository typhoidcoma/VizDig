# The machine's numbers

The excavator is modeled on the 36 t class, using Caterpillar's sheet for the 336 with a 6.5 m reach boom. This page says where each number comes from. The values live in `Source/VizDig/MachineSpec.h` and on the excavator itself.

## From Caterpillar's 336 sheet

| Figure | Value |
|---|---|
| Operating weight | 36,600 kg |
| Net engine power | 232 kW |
| Main pumps | 2 x 279 L/min |
| Pressure, boom, stick and bucket | 35 MPa |
| Pressure, swing | 29.4 MPa |
| Swing speed | 8.75 rpm (52.5°/s) |
| Swing torque | 144 kN.m |
| Travel speed | 4.7 km/h (130 cm/s) |
| Boom cylinders | 2 x 150 mm bore, 1,440 mm stroke |
| Stick cylinder | 170 mm bore, 1,738 mm stroke |
| Bucket cylinder | 150 mm bore, 1,151 mm stroke |
| Reach boom with stick cylinder; 2.8 m stick with bucket cylinder; 2.27 m³ bucket | 3,220; 1,800; 1,590 kg |
| Counterweight | 7,560 kg |

The 3D model isn't an exact 336. Its cylinder strokes are shorter, its stick is 2.35 m, and its bucket has no four-bar linkage. So two bores are adjusted: the boom's to 166 mm, so a full stroke takes the same oil and lifts as much, and the bucket's to 142 mm, to match the digging force.

## How speed is worked out

Every move costs oil: cylinder area times speed. The pumps have a fixed amount to give.

- **Working several levers at once slows them.** Boom, stick and bucket all at full lever get 38% of their full speeds.
- **Heavy work slows the arm.** The engine can't supply full flow at full pressure, so flow drops as pressure climbs.
- **Near 35 MPa the relief valve opens** and the joint stalls.
- **Above 38 MPa a cylinder gives way.** With the lever at rest its oil is shut in, and a relief valve on that line is all that protects it. Drive the bucket into the pit's wall and the stick slips. The swing slips too, when dirt pushes the bucket sideways.
- **The swing is served first**, as the boom, stick and bucket share what is left.
- **The arm's own weight counts.** Reaching out at ground level, holding it up takes 27% of the boom's strength.
- **Swing starts and stops depend on what is turning**: motor torque over the inertia of the house, counterweight, arm and load. Tucked in and empty it gains 51°/s each second. Reaching out with 2.5 t it gains 15°/s, so letting go of the lever at full speed coasts much further.

## Tracks

- **Each track has its own motor**, fed by one of the two pumps. Turning is only the difference between them. With one track stopped, the machine pivots around it.
- **Turning is hard work**, because it drags the tracks sideways over the ground. The usual formula for tracked vehicles gives the moment: grip x weight x track length / 4, and less on wider curves. Turning on the spot takes about two thirds of the strongest pull.
- **The motors shift themselves to low gear** above 45% of the strongest pull, and back up below 30%. Low is 64% of high, or 3.0 km/h, from the 3.2 and 5.0 km/h on [Hitachi's ZX350LC-7 sheet](https://l-lynch.com/uploads/Product%20Specification%20Sheets/Lynch-ChameleonExcavators-Hitachi-ZX350LC7.pdf). Caterpillar only gives the top speed. The shift points are estimates.
- At full lever the machine pivots at about 15°/s and turns on the spot at about 22 to 29°/s.

## Checks against published figures

| Figure | VizDig | Published |
|---|---|---|
| Boom from ground to full height | 3.5 s | 3.3 to 4.1 s, Komatsu PC350-7 shop manual |
| Bucket curl, full stroke | 3.3 s | 2.9 to 3.5 s, Komatsu PC350-8 shop manual |
| Stick digging force | 165 kN | 144 to 185 kN by stick length, Cat 336 (ISO) |
| Bucket digging force (bore adjusted to match) | 209 kN | 210 kN, Cat 336 (ISO) |

The two shop manual times came from search extracts. The full manuals have not been checked, and the extracts did not say exactly which copy each came from.

`VizDig.Machine.MatchesPublishedFigures` checks these on every test run.

## Before and after

| Full lever | Before | Now |
|---|---|---|
| Boom up | 36 cm/s, which needs 763 L/min | 21.5 cm/s |
| Boom down | 36 | 30 |
| Stick in / out | 48 / 48 | 41 / 48 |
| Bucket curl / dump | 46 / 46 | 36 / 43 |
| Swing | 50°/s | 52.5°/s |
| Travel | 110 cm/s | 130 cm/s |

## Balance on the tracks

The machine is one rigid body that stands on its tracks. Nothing holds it down but weight, and nothing holds it in place but friction. The arm's weight, its starts and stops, the load in the bucket and the push of the soil all act on it. So it can:

- **Lift its tracks** when the arm pushes down harder than the machine's weight can hold. On hard ground you can jack it up.
- **Slide** when the arm pulls harder than the tracks grip. Lifting the front takes weight off the tracks, so that happens sooner.
- **Rock** when the arm stops suddenly.

You can drive with the bucket in the ground, to push or drag dirt. The tracks pull with up to 295 kN, as on the sheet, but they usually lose grip at about 250 kN and spin. They slow down as the load grows, because the engine has only so much power. Driving and working the arm at once share the oil.

Its footprint is Caterpillar's: 4.04 m between end rollers and 2.59 m between tracks. The 3D model's tracks are slightly bigger.

The sheet rates lifting at 75% of the load that would tip the machine. The test hangs a weight in the simulation until it tips and compares, without the bucket:

| Rated lift | VizDig | Caterpillar 336, 3.9 m stick |
|---|---|---|
| Over the side, 6 m out | 8,880 kg | 9,150 to 9,850 kg |
| Over the side, 7.5 m out | 6,740 kg | 6,750 to 7,850 kg |
| Over the front, 7.5 m out | 10,750 kg | 10,750 to 10,950 kg |

One number was set to fit these: how far behind the swing center the house balances (1.2 m). `VizDig.Machine.TipsAndSlides` checks them on every test run.

## Standing on real ground

The tracks stand on the ground as it is now, scanned about eight times a second, not on a flat floor. Around the pit they stand on hard ground with the ruts earlier traffic left.

- **Each track has seven rollers.** Each one feels the ground under it, so the machine leans on a slope, tips into a hole and climbs a pile. The tracks bridge a narrow trench, as real ones do.
- **Loose dirt gives way.** The depth follows Bekker's pressure-sinkage law, the standard one in off-road vehicle engineering. On 30 cm of loose dirt the machine sinks 2.7 cm. The dirt remembers how far it was pressed, so a second pass sinks less.
- **The tracks press the simulated dirt too.** They are solid shapes in the soil solver, with a moving belt, so they roll over dirt and don't plow it. The dirt under them packs tighter for good: in the test, from 1.22 to 1.16 times its volume in the ground.
- **Firm ground** gives about 1 mm and keeps no mark.
- **They stop** where the machine would lean more than 14°, where dirt would catch its belly, at banks over 45 cm, and at the edge of the site.

The 3D model's tracks are wider apart and longer than Caterpillar's. The ground is read under the tracks you see, and the forces act where the real ones would be, so the balance stays right.

`VizDig.Machine.TracksStayOffHoles` and `VizDig.Soil.TracksPackLooseDirt` check all this. `VizDig.Machine.Demo 6` drives over a hole and a pile, and `7` drives the bucket into the pit's wall.

## Breaking it

A real 336 can be wrecked by bad driving, so this one can too. What does harm comes from "Restricted Operation" in [Caterpillar's 336E operator's manual](https://www.gawest.com/assets/uploads/CAT-336E.pdf) (SEBU8559), pages 193 to 195.

| What you do | What wears | The manual says |
|---|---|---|
| Force a cylinder past its relief valve | That cylinder. At 1.5 times the valve's pressure it bursts in about a second, and never in less than half a second | |
| Slam the bucket into solid ground | Frame | Don't use its dropping force as a hammer |
| Swing the arm into a bank | Swing drive | Repeated stops against a bank damage the structure |
| Swing with the teeth in the ground | Swing drive | Don't |
| Dig by driving | Frame | Don't use the travel force to dig |
| Run a cylinder hard into its end | That cylinder, more with a full bucket | Leave a small margin of play |
| Lift the tracks and let them drop | Frame | Lower the machine smoothly |

A part that reaches 100% ends the job. So does any of these:

- Swinging a load over the truck's cab. The manual says never to.
- Leaning past 35°, the steepest the manual allows it to travel
- Touching the truck or anything on the site
- Running out of time, at three times the target time for the pit

When a cylinder bursts, oil sprays from its seal and the arm sags on its own weight. Real oil at that pressure leaves as a fine jet that can cut skin. Here it is slower, so that you can see it.

The manual gives no amounts. How much wear each mistake costs is an estimate, and it is far faster than real wear, which takes months. `VizDig.Machine.AbuseBreaksIt` checks it. Wear follows a load averaged over about 0.1 s, because a valve sheds a shorter jolt. In the game, `VizDig.Machine.Demo` 7 to 11 ram the pit's wall, slam the bucket, swing into the pit's sides, swing a load over the cab and jack the machine up. The 35° lean is the one that hasn't been reached by driving.

### Feeling it coming

An operator feels strain through the seat before anything breaks. On an Xbox controller the two motors stand in for that:

- **A low rumble** grows as a joint nears a stall, when a load builds on a cylinder that is holding still, and as soon as the arm lifts the tracks.
- **A sharp buzz**, with a rising whine from the hydraulics, comes as a relief valve starts to open. The whine is there on a keyboard too.

It uses the same loads that do the damage. In `VizDig.Machine.Demo 11`, which jacks the machine up until the boom cylinder bursts, a clear rumble starts about 3.5 s before the burst. A normal scripted dig stays quiet. How strong each one is was chosen by feel, not measured on a real machine. `VizDig.Machine.StrainIsFeltFirst` checks the order, and `VizDig.Rumble 0` turns it off.

## The dirt

Red Beaumont clay, the stiff, sticky clay under much of Houston. Texas builds highway embankments from it, so it has been tested in the lab many times.

| Figure | Value | Source |
|---|---|---|
| Weight in the ground | 1,910 kg/m³ | Clay compacted for the state's tests: 96.3 lb/ft³ dry, plus 24% water |
| Swell | 1.22 times the volume | Caterpillar, clay in its natural bed (load factor 0.82) |
| Weight once dug | 1,570 kg/m³ | Follows from the two above |
| Friction angle in the ground | 20° | Measured, freshly compacted red clay |
| Friction angle of dug clods | 35° | Lumps of dry clay pile at 25 to 40° |
| Cohesion in the ground | 25 kPa | In between, see below |
| Cohesion once broken up | None | Simplified. Wet clay sticks to itself and to the bucket |

Clay is much stronger when it is loaded fast than when it is loaded slowly. The same clay measures about 13 kPa over days and about 96 kPa in a quick test on fresh samples. Real ground near the surface is cracked and weathered, so VizDig uses 25 kPa. Squeezed on its own, that holds 71 kPa, in the lower half of what OSHA calls Type B soil (48 to 144 kPa). The simulated clay is at the easy end of what this ground can be.

## Still estimates

- Rod diameters, so the speed and strength of cylinders pulling in
- Boom-down, stick-out and bucket-dump speeds
- The share of engine power that reaches the oil (85%), and the boom coming down on 30% of the usual oil
- Where each part's weight sits
- When the travel motors change gear
- How well the tracks grip: 0.7 times the weight on them. The sheet's strongest pull, 295 kN, is 0.82 times the weight, so real grip on good ground is at least that
- How far firm ground gives under the tracks (about 1 mm at rest)
- How strong the clay is in the ground, between two measured values
- Bekker's numbers for how the tracks sink, which are for wet sandy loam and not clay. They are Wong's figures for upland sandy loam at 51% moisture, checked against table 1 of [a NASA report](https://ntrs.nasa.gov/citations/20250006958) that quotes his book
- The pressure where a cylinder gives way (38 MPa), and how fast it slips. It can't be less than heavy lift, which is 38 MPa on Caterpillar's sheet. A search extract gives 38 MPa for the bucket's valve on the smaller 320 GC. No figure for the 336 turned up
- When loose dirt starts to pack (10 kPa) and how much
- The steepest ground and tallest bank the tracks take
- The pressure where a cylinder bursts, and all the wear figures
- How fast levers take effect (0.4 s to full cylinder speed, 0.25 s to stop)

## What it still can't do

- The machine can't roll over. Leaning past 35° ends the job instead.
- Only dirt inside the pit gives way under the tracks. Dirt spilled around it is simulated, but the tracks don't feel it.
- Packed dirt springs back more than it should, because the simulated soil is so soft. In the test, a track that sinks 4 cm leaves a rut of 1.3 cm.
- The marks on hard ground are painted on, not pressed in.
- Soil is much softer than real ground when squeezed, so that it can run live.

## Sources

- [Evaluation of shear strengths for Texas clays, report 5-1874-01-1](https://library.ctr.utexas.edu/ctr-publications/5-1874-01-1.pdf), tables 3.1 and 3.2, for the red Beaumont clay
- [OSHA soil classes](https://www.osha.gov/laws-regs/regulations/standardnumber/1926/1926SubpartPAppA)
- [Angles of repose](https://en.wikipedia.org/wiki/Angle_of_repose), for lumps of dry clay
- [Caterpillar 336 specifications](https://www.hawthornecat.com/wp-content/uploads/2021/03/336-Specs.pdf)
- [Caterpillar 336E operation and maintenance manual, SEBU8559](https://www.gawest.com/assets/uploads/CAT-336E.pdf)
- [Caterpillar earthwork reference tables](https://www.cat.com/en_US/articles/ci-articles/earthwork-volumes-reference-tables.html)
- [NASA/TM-20250006958](https://ntrs.nasa.gov/citations/20250006958), table 1, for the track sinkage numbers, quoting J. Y. Wong's *Theory of Ground Vehicles*
- [Komatsu PC300/350-7 testing and adjusting](https://www.scribd.com/document/545957290/PC300-Testing-Adjustments) and [PC350-8](https://www.scribd.com/document/575357900/PM-Clinic-350-8), via search extracts
- [Guidelines for soil values in earthmoving](https://www.scribd.com/doc/283911219/Guidelines-for-Spreadsheets), via a search extract
