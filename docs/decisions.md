# Decisions

Newest first. Each entry says what was decided and why. Older ones are kept as written, so some describe things a newer entry has replaced.

## 2026-12-28: Dug dirt casts shadows

The trench had no shade in it, and the pile had no shadow beside it. There were two causes:

- Unreal turns shadows on for meshes but off for custom components, and the dirt is a custom component.
- Virtual shadow maps skip a draw whose size only the GPU knows. The dirt is drawn that way, so turning shadows on changed nothing.

The dirt now has a second draw just for shadows, sized by the number of clods counted a few frames earlier. Undug ground casts from about 8 cm lower. Otherwise its clods cover flat ground in specks of shadow. The edge of the cut still shades the hole.

It costs about 1.0 ms a frame on an RTX 3090, at the start of a level 5 dig and late in a level 1 dig. `VizDig.Soil.Shadows 0` turns it off. Only the drawing changed, not how the dirt moves.

## 2026-12-28: The script can dig by its sensors

The scripted dig used to read the exact ground, which no real machine can. Now it can go by a lidar map, the bucket's own path and a measured position instead. Exact ground stays the default, and the score always uses it.

- A lidar on the roof can't see the near part of a trench's floor, because the rim is in the way. A second one at the same height can't either. The bucket has been there, so its path fills in what no lidar sees.
- The path is the lip's, not the tips of the teeth. Dirt is left standing between the teeth, and going by the tips read 5 to 9 cm too deep.
- Dirt that falls back after the bucket leaves goes unseen from the roof, so with roof lidars the near end of the map reads 10 to 15 cm too deep.
- The first map dropped to every low reading at once but needed several matching ones to rise. Steep walls give readings that jump around, so the trench came out too wide. Readings of ground in view are now averaged both ways, and only a jump of more than 25 cm has to be seen for half a second.
- Arm parts and falling dirt were also taken for ground. Points on any part of the machine are now left out.
- The cameras on the roof rail now work, but only while recording. Each pixel is labeled by drawing the picture's depth again without the dirt, the machine or the truck, and seeing what changed.
- On level 1, two lidars add about 0.7 ms a frame and recording 0.4 ms more, on an RTX 3090. The slowest 1% of frames goes from 16 to 19 ms, and to 22 ms while recording.
- Two lidars are the default: one on the front corner of the cab roof, one under the boom. A [research excavator in Korea](https://dongjaelee95.github.io/files/2024RAM.pdf) pairs a cab lidar with one under the boom for the same reason, and [ETH Zurich's](https://www.vision-systems.com/embedded/article/55017241/autonomous-excavator-builds-retaining-wall) has one on its arm.
- The boom lidar moves with the boom, so it also takes on the error in the boom's measured angle. The bucket and stick stay at least 1 m clear of it.
- On level 1, with three sets of sensor errors, the boom spot scored 83.4 to 84.5, the roof's other corner 79.2 to 82.8, and a single roof lidar 55.5 to 77.7. The runs are in [soil-test.md](soil-test.md#digging-by-sensors).
- The lidar view colors the ground around the dig by which lidar saw it.

## 2026-12-28: Dug dirt no longer vanishes after a long dig

After a long dig by hand, a corner of the pit went missing and flickered. The dirt was still there. It just wasn't drawn.

- **The cause was a limit on how many grains are drawn.** On level 1 it was 177,000. Dirt spread out in a pile shows nearly all its grains, and 15 t of it wants about 250,000. The grains that didn't fit were dropped in whatever order the graphics card finished, so whole areas opened up, different ones each frame.
- **Gaps inside loose dirt no longer count as open air**, so buried grains aren't drawn.
- **Level 1 now has room for 380,000 grains.** A 30 t pile takes about 320,000. The big pits already had 461,000.
- **Trench walls are drawn three cells deep instead of one.** The lit wall of the pit showed through the gaps between the grains, before this fix too.
- **If it ever runs out again, it leaves out an even share from everywhere**, and the same grains every frame.
- Only the picture was wrong. Scores, loads and forces come from the solver.

`VizDig.Soil.AllVisibleDirtIsDrawn` checks all of it.

## 2026-12-27: Undug ground is joined to the ground around it

The simulated dirt is a box cut out of the site. Its undug clay only rested against the edge of that box, so the whole block could shift as the bucket worked, and its sides fell into the trench. Real clay goes on past the edge.

- **Undug dirt within a cell of the box's edge is now held in place** until it is strained enough to break. Dug dirt still moves freely there.
- **It seems to help in full digs, but the evidence is thin.** The same script on level 1 scored 84.9, 85.1 and 84.4 with this rule, in about 305 s each time. Without it, one run took 391 s and scored 68.0, and another took 326 s and scored 84.2.
- **It doesn't stop every cave-in.** A script with more finishing passes still lost a side in one of two runs with the rule in, and scored 72.4 and 81.6.
- A replay of the bucket's path alone showed no difference, so this rests on a handful of full runs.

## 2026-12-27: The script keeps the whole bucket inside the lines

The ground around the trench kept caving in. The main cause was the script. It kept the teeth inside the box, but the back of the bucket reached up to 90 cm past it and pushed the bank over.

- **Below ground, no part of the bucket may be planned more than a few centimeters past the lines**, whatever its angle. This replaces separate rules for each move.
- **It backs up to square the far end**, on the trench and on the wide pits. From close by, the arm can't hang the bucket straight down there. The bulk comes out from close by, where the arm is strong. Then it backs up for the far end and comes forward again for the near one.
- **It doesn't polish for long.** The bucket has 3 cm to spare on each side, less than a grid cell, so every trip wears the sides. Versions with more finishing passes often brought a side down near the end and lost up to 19 points of the share on grade.
- **It no longer stops the moment it passes.** It finishes the job like a player who wants the points.

Still open: the last 45 cm at the near end stays 10 to 20 cm high.

## 2026-12-27: Topsoil stays on ground that only shifted

Topsoil was taken off any spot that moved 1.2 cm, so ground that had settled a little suddenly showed as rows of clods. It now takes 2 cm of dirt on top or 5 cm of sinking, averaged over the cells around it.

## 2026-12-27: Loose dirt falls between the bucket teeth

The gaps between the teeth are about two grid cells wide, so dirt in them was held up by steel that isn't under it. Two rules fix that:

- Dirt counts as heaped in the bucket only when the bucket floor is under it. Before, the floor line carried on past the lip.
- Loose dirt beside the teeth falls freely when there is no steel and no other dirt right below it. Ground nobody has dug keeps its bond.

Dirt still rests on the teeth themselves and on the last cell in front of the lip.

## 2026-12-27: The dirt is finer, 7.5 cm cells instead of 10

The faster solver left room for it. The big pit went from 933,120 to 2,211,840 particles, and the trench from 394,240 to 955,800.

- **All 17 soil tests pass at 7.5 cm with the same limits.** They are now laid out in whole cells of whatever size the game uses, so they always test the dirt the game uses.
- **One test changed when it measures.** Dirt sliding off steel was timed while the layer was still letting go. It is now timed from 0.4 to 0.7 s. By then 5, 7.5 and 10 cm cells all slide at nearly the same rate.
- **Undug ground stays asleep unless it moves faster than 0.4 m/s.** Loose dirt still wakes at 0.1. A push used to wake a third of the pit just by shaking it. Ground that gives way breaks, and then it counts as loose. The tests' loads and forces changed by less than 1%.
- **The number of particles drawn follows the size of the pit.** The old limit of 240,000 was too low for the big pit.
- **The trench is 5.63 x 4.43 x 2.03 m**, the nearest whole cells.
- **It costs speed in the worst case.** A deep dig in the big pit runs at 42 to 61 fps in the editor on an RTX 3090.

Levels 1 to 5 have since been scored again at 7.5 cm, see [soil-test.md](soil-test.md#trench-walls-and-the-scripted-level-1-2026-12-27). The standard job hasn't, so its scores, and the saved script run in `ScriptRun.json`, are from 10 cm.

## 2026-12-27: The dirt solver sorts first, and runs 2 to 3 times faster

Adding particles to the grid took about 63% of the GPU's frame in a deep dig. Each particle did 108 separate additions to shared memory, and neighbors waited for each other.

- **Awake particles are copied out once a frame, sorted by where their grid points are.** Groups of up to 64 add up their shares privately, then write each total once. At the end they go back to their own places, so drawing sees no change.
- **The bucket's load is added up the same way**, because everything in the bucket adds to the same few numbers.
- **The results match.** With rounding locked in both versions, 26 of 26 test runs were identical, bit for bit. Locking the rounding changed the last digits from the version before. The tests now log a fingerprint of every run, so the next speed-up can be checked the same way.
- **Tried and dropped:** storing the grid block by block. It gained almost nothing.
- **Pit sizes snap to whole cells**, so other cell sizes can be tried.

Numbers are in [soil-test.md](soil-test.md#sorted-particles-2026-12-27).

## 2026-12-27: You can feel the machine strain

Digging too deep broke cylinders with almost no warning. The controller never shook, and the hydraulics only whined once the arm was already giving way.

- **The controller now rumbles with the load**, and most of all when the bucket lifts the machine. [machine.md](machine.md#feeling-it-coming) has the details.
- **The damage rules are the same.** This is feedback a real machine gives, not a helper.

## 2026-12-27: Lumps that turn, and one ring instead of solid paint

- **Lumps turn as the dirt moves.** Each lump was drawn at one fixed angle, so moving dirt slid and stretched like jelly. The solver now keeps how far each particle has turned, from the spin of the dirt around it, and the lump is drawn at that angle. Pieces in the air also tumble a little on their own, which is only for looks. None of this changes forces or loads.
- **The ground is still softer than real clay**, 1 MPa, so some give is left up close. Twice as stiff would take about 1.3 times as many solver steps.
- **The grade shows as one ring** sweeping out from the middle of the job in the grade colors, over a faint tint. Solid paint hid the dirt.
- **The paint shows on ground that hasn't been dug.** The topsoil decal covered it. Its sort order was -10, which the renderer reads as unsigned, so it drew last. It is now 1, and the paint is 10.

## 2026-12-27: Level 1 is a trench

Level 1 was a shallow box about 3.6 x 2.7 m. It took two lanes side by side, which is a lot to ask of someone who has never driven one.

- **The trench is one bucket wide (1.5 m), 2.6 to 3 m long and 90 to 120 cm deep.** That is just under 4 feet, where a real trench starts to need a ladder. It holds about 4.4 m³, more than twice the old box.
- **The machine starts in line with it**, so it is dug from one spot. It stands 5 m back from the near end. From closer, the arm can't hold the bucket upright at the far end, which left that end 17 to 20 cm high.
- **The ground that can be dug follows the job.** The trench sits in 5.6 x 4.4 x 2 m of simulated dirt, which is 394,000 particles instead of 933,000. `FDigPlan::Pit` sets it.
- The later levels are still wide pits. Moving the machine is part of those.

The script ran pit 1 three times while this was being set up. One run was stopped early because of a bug. The other two peaked at about 60% and 64% green, then lost some of it on the last loads and ended at 57 and 58%. That is why the script was made to stop when it passes, which has since been undone. In the last run it would have stopped after about 3 minutes 15 seconds, with 61%.

## 2026-12-27: One rule to pass

The goal was 80% within tolerance on every level. Nobody had reached it since the script stopped digging outside the box, and the screen never said what it took to win. So this lowered the bar as well as making it clearer.

- **Turn 60% of the box green.** The mark is the same on all five levels. They get harder because green gets tighter, from 5 cm on level 1 to 2.5 cm on level 5. At 5 cm the script gets about 80%, and at 3 cm it gets 55 to 63%. Levels 4 and 5 haven't been run with today's script, so the mark may change there.
- **Digging outside the box can lose the pass.** The limit is a quarter of the box's volume, which is also where the Care points run out. Dirt pushed back in counts.
- **A run ends as PASSED, NOT PASSED or FAILED.** Not passing says what was missing. Failing is for breaking something, hitting something, leaning too far or running out of time, and gives no score.
- **Time doesn't decide a pass**, short of the time limit. It is 20 of the 100 points.
- The task and its rules show until the clock starts. Once the box is green enough, A or Enter finishes.
- The script stops as soon as it passes (undone later the same day). Its older runs went on toward 80%, so their times don't compare.

## 2026-12-27: Stay inside the lines

The script reached its grade partly by digging outside the box. It went in half a meter past the far line, dragged out past the near one, and cut slanted sides because a swung arm digs on an arc. On the standard job it dug 1.8 m³ more than 15 cm past the lines, next to a 6.7 m³ pit. On a real trench that dirt has to be put back and compacted, often at the contractor's cost. The game didn't notice, for the script or for a person.

- **The game measures it now.** Ground dug more than 15 cm past the lines and more than 5 cm deep counts as past the lines. It shows live, is red on the map, is in the report, and costs Care points at the same rate as digging too deep. The 15 cm is the 6 inches each side that [a Miami Beach public works spec](https://www.miamibeachfl.gov/city-hall/public-works/engineering-division/section-5-1-general/section-5-9-excavation/) allows for one kind of digging. The 5 cm leaves out track ruts.
- **The script works the way [Caterpillar advises](https://www.cat.com/en_US/articles/for-owners/tips-for-digging-and-trenching-with-your-excavator.html).** At the far line the bucket goes in as upright as the arm can hold it, about 60 degrees, and flattens as it comes away. At the near line it stops, curls and lifts straight up.
- **It moves over to dig the other side.** For each side it stands where the arm points straight along that line. That makes four places to stand instead of two on the standard job, about a minute of driving.
- **It empties the bucket after nearly every pass.** Going back for more with dirt aboard spilled 100 to 250 kg each time. Before, much of that landed outside the box, where it didn't show.

One run each, all scored with today's rule:

| | Past the lines | Score | Within 3 cm | RMS | Time |
|---|---|---|---|---|---|
| Standard job, before | 1.84 m³ | 65.3 | 59% | 4.0 cm | 381 s |
| Standard job, now | 0.11 m³ | 69.7 | 55% | 5.4 cm | 540 s |
| Level 3 pit 3, before (loam, with a truck) | 2.11 m³ | 62.2 | 53% | 4.2 cm | 481 s |
| Level 3 pit 3, now | 0.21 m³ | 74.8 | 63% | 4.3 cm | 510 s |

Levels 2, 4 and 5 have not been run with this version. Most of what is left to cut is a strip about 30 cm wide along the near and far lines.

With a truck there is no room to move over, so the sides are still cut on an arc.

## 2026-12-27: Newton's tests, not its solver

NVIDIA's Newton has an implicit soil solver in the same family as this one. It takes bigger steps. Switching was looked at again and turned down.

- Another team ran Newton's solver against lab experiments at several step sizes. At the big steps it needs to run live, fast-moving soil stopped short, and digging forces needed about ten times the work to settle.
- It runs in Python, outside Unreal.
- The small steps here already land close to the same experiments, at about 10 ms a frame or less.

What was taken is the experiments. They run as an automation test, and they showed that the friction here was too strong wherever soil can't move sideways. That is fixed. Results are in [soil-test.md](soil-test.md).

## 2026-12-27: The dirt is red Beaumont clay

The site is a red clay site in Texas, but the dirt was loam. It now follows the clay under Houston, which the state has tested in the lab. It is a quarter heavier and three times as sticky, so it takes more force to dig.

## 2026-12-27: Grade first, trucks later

- **Jobs pile the dirt beside the cut, with no truck.** That is how trenches are often dug, and it leaves one thing to learn: grade. Loading a truck will come back as a harder kind of job. Until then `VizDig.Truck 1` turns it on, and nothing about it was removed.
- The script lays the dirt in a row along the cut. It aims to keep it 60 cm back from the edge, which is [OSHA's rule for trenches](https://www.osha.gov/laws-regs/regulations/standardnumber/1926/1926.651). Nothing checks that yet, for the script or for a person.
- Best runs with and without a truck are kept apart.
- **The script swings, dumps and comes back at full lever.** It used to follow a timed plan that used about a quarter of the machine's strength. Now it watches where the bucket is, and the pumps, swing motor and weight set the pace. None of the machine's limits changed.
- **It only goes in on its teeth in deep layers.** In the last thin layer that left more loose dirt behind, and the grade got worse: 58% in tolerance against 63%.

The standard job, one run each. None of them wore the machine:

| | Score | Within 3 cm | RMS | Time |
|---|---|---|---|---|
| Truck, before | 76.1 | 63% | 3.8 cm | 522 s |
| Truck, now | 75.8 | 63% | 3.8 cm | 384 s |
| Pile, now | 75.2 | 62% | 3.8 cm | 382 s |
| Pile, again | 76.7 | 64% | 3.8 cm | 366 s |

To the pile, a load takes about 3 s to lift and swing, 3 s to dump and 4 s to come back. A clip of a real machine trenching shows about 3, 2.5 and 4 s. Digging is still slower than an operator, because a shallow pit takes two pulls to fill the bucket. `ScriptRun.json` is now the pile run. Levels 2 to 5 have not been scored with this version.

- **The job report has the score at the top**, up to 7 cycles, and columns that line up.
- **Fine dirt runs off a full bucket.** It falls from the lowest edges, most as the bucket leaves the ground and then with how fast it moves. This is only for looks: up to 3,000 grains that aren't in the soil simulation and don't change the load. In one run, frames with dirt in the bucket took about 0.6 ms longer than frames without.

## 2026-12-27: Lumpier dirt, a steadier truck, and an assist like the real one

- **Grade assist also works the bucket.** Within 10 cm of grade, moving only the stick runs the boom to follow the grade and the bucket to keep its angle, as [Caterpillar's does](https://www.cat.com/en_US/products/new/technology/grade/grade/15969804.html). The stick slows down when the bucket can't turn back fast enough. Holding the button pauses it, and a tap turns it off. It is still off by default and scored separately.
- **Dirt has lumps.** Some particles are drawn as one rough piece up to about 25 cm across, and a few of those are pale rocks. Whole patches of ground are lumpier than others. This is only how it looks: the solver still knows one kind of dirt, and a rock can't stop a tooth.
- **The truck no longer shakes when it dumps.** It rolled by up to 5.9 degrees, about three times a second, because the springs treated a load in a raised bed as if it sat low. The load's height now counts, and the roll stays under 0.25 degrees. `VizDig.Machine.TruckSettlesUnderLoad` checks it.
- **The truck's rams are two parts each side, aimed from pin to pin.** They lean outward, and the rods used to run beside their barrels.
- **The script digs more like an operator.** It goes in on the teeth, curls through the pull, cuts deeper layers, and swings to the truck in one move when it can. A cycle with one pull takes about 29 s. Caterpillar's Performance Handbook puts a typical one for this size at 19 to 22 s.

## 2026-12-27: The script can dig the deep pits

The script burst the boom cylinder on levels 4 and 5. It was the script's fault, and the machine was right to break.

- **It keeps the bucket tilted until its heel is clear of the bank.** Laid flat at the far end of a deep cut, the heel lands on dirt that hasn't been dug and lifts the machine. This only applies to banks over 35 cm, so the standard pit is dug as before.
- **It no longer pushes down harder when the bucket lifts the machine.** It allows for how high the machine stands, and took being jacked up for standing high. That allowance now stops at 5 cm.
- **Deep pits get up to five finishing passes** instead of three, because the bank keeps crumbling onto the floor.
- **Cylinder wear follows a load averaged over about 0.1 s.** Ramming the pit's wall still costs a lot: 29% of the stick cylinder in one run.
- **`VizDig.Machine.Demo 12` drives in from a random start and then digs.** It checks that a start can be driven from. It uses the same search that places the starts.

Results are in [soil-test.md](soil-test.md). Level 5 still misses its goal by a lot.

## 2026-12-26: Loads count the heap, and heaps come to rest

- **The scale counts dirt heaped above the rim**, in the bucket and in the truck. It used to stop at the rim. On one full dig the pit lost 13.1 t and the scale showed 11.5 t. The truck's springs, which feel the soil's real force, gave it away. The two now agree within about 3%.
- **Grains nearly at rest on steel lock together.** A heaped bucket used to dribble 5 kg/s for as long as it was held. Up to 0.6 g is now resisted at crawling speed, and that force is passed on to the steel, so the load still weighs what it should. The ground is untouched.
- **The bucket's thin edge holds dirt that isn't moving.** It was held only as far as steel fills a cell, which let dirt at rest sink through at about 1 cm/s. A moving edge cuts as before.
- **The machine moves in slices of at most 10 ms.** Leaning on hard ground lifted the tracks 21 cm at 60 fps and 8 cm at 30 fps, because big steps were refused. Wear and loads now match at both.
- **A knock can't burst a cylinder by itself.** It takes about half a second of overload. Before, one bounce on the bucket while jacking could end the job.

## 2026-12-26: Sound follows the machine

- **Every sound is driven by the simulation**, not by the buttons: oil flow, load on the joints, track speed, bucket speed in the dirt, and kilograms falling or landing. A cylinder forced past its relief valve screams before it bursts.
- **The engine holds its speed** as a governed diesel does, so load is heard as a deeper note. It drops to idle five seconds after the levers are let go. This is only heard. The pumps don't lose power at idle.
- **CC0 recordings only**, so the files can sit in the repository. gfxsounds.com was the first idea, but its license forbids passing the files on.
- Unreal's own audio does the rest: distance, direction, and a low-pass filter for the closed cab. `VizDig.Sound.Volume` sets the loudness.
- Sounds load when play begins. Loading them in the class constructor locks them, and importing a new version over a locked one crashes the editor.
- **Digging is a rockslide and a landslide, slowed down.** The first version was gravel shoveled into a wheelbarrow, which sounded tinny.
- **When a job ends, the work goes quiet at once.** The engines idle until the report comes up, then run down.
- `VizDig.Sound.Solo Dig` plays one loop alone, for tuning.
- Levels were set from recordings of the game's output, about -21 LUFS. They were not balanced by ear.

## 2026-12-26: The site has ruts

- **Ruts are cut into the ground mesh, not drawn with decals.** The sun is low, so a flat decal gives itself away. Old tread prints are then stamped in the bottoms, through the same texture as the live ones.
- Up to 22 trails from haulers, loaders and diggers wander the pad, up to 20 cm deep, and steer around whatever stands there. The seed decides them, like everything else on the site.
- **The excavator's tracks feel them.** The truck has a graded lane and doesn't.
- The pit, the digging spot and the truck's lane have none. Within the soil solver's reach they are 4 cm at most, less than one clod, because the solver takes that ground to be flat.
- Ground squares near the machines went from 28 to 16 cm, to hold the shape of a tire's rut.

## 2026-12-26: A little glare

- Bloom now uses Unreal's convolution method, which spreads light the way a lens does, and the sun adds a faint haze when the camera faces it. The usual digging view hardly changes.
- The old lens flare setting is off. No dirty lens, fringing or streaks, because they look fake. There is a trace of film grain.

## 2026-12-26: The edge of the pit is hidden

- The pit's clods and the ground around it used different looks, and met in a straight line. Untouched dirt now wears the ground's own material as a decal (`M_Topsoil`), which goes away cell by cell once a cell's height changes by more than 1.2 cm.
- The ground no longer turns to loose dirt in a ring around the pit.

## 2026-12-26: Break the machine and you fail

Only touching something used to end a job. Now rough handling wears out parts, and a broken part ends it. So do running out of time, leaning past 35° and swinging a load over the truck's cab. The list is in [machine.md](machine.md#breaking-it).

- **The rules come from Caterpillar's operator's manual**. How much each mistake costs is an estimate, because the manual gives no amounts.
- **Wear adds up**, because the manual describes damage that builds. A cylinder far past its relief pressure goes in about a second, with a warning first.
- **Lifting the tracks is allowed.** The manual lists it as normal use. Dropping them is what does harm.
- **The time limit is three times the target.** That is loose on purpose, for people who have never driven one. `TimeLimit` on the job sets it, and 0 turns it off.
- The report waits 3.5 seconds after a failure, so you see what happened.

## 2026-12-26: The tracks stand on the real ground, and the arm can give way

The machine used to stand on a flat floor and was kept away from anything dug. Now each roller stands on the scanned ground, sinks into loose dirt and presses it down.

- What holds the machine up is worked out on the CPU from the ground scan, not read back from the soil solver. The solver's soil is softer than real ground and its answers arrive a few frames late, so a 36-tonne machine would bounce on it. Bekker's law with a memory for each cell (the Soil Contact Model, as in Project Chrono) avoids both.
- The solver gets the tracks as moving shapes and pushes its dirt aside or packs it. Nothing comes back from that, so no support is counted twice.
- A cylinder now slips when its load passes 38 MPa. Before, the arm was rigid however hard the tracks pushed.
- Loose dirt packs down when squeezed, up to its volume in the ground.
- Tracks still stop before the machine would lean past 14 degrees. Tipping over is not simulated.
- The scripted standard job still finishes in 9 trips, in 488 s. It scored 72.9 with 58% in tolerance, against 77.5 and 66% before. That is one run each, so it isn't known how much is this change and how much is chance.
- Later the same day the script learned to allow for how the machine stands, about 3 mm high and 0.1 degrees nose-up. Two runs since then both scored 76.5 with 64% in tolerance.

## 2026-12-26: One layout for the controller, and a pause menu

Playing it showed the controller was all over the place. This replaces the earlier gamepad choices below.

- **The boom ran backwards on a real controller.** Unreal flips the up and down axis of the right stick on its way to the game. Earlier tests put values in after that point, so they missed it. It also made the right track run against the left. Checks now go in where a real controller does.
- **The sticks only ever work the arm.** Each hand has one track, like the pedals in a cab: the trigger is how hard, and holding the bumper above it is backward. So backing up is as fine as going forward.
- **One dead zone, not two.** The engine and the game each had one, so more than a third of the stick did nothing.
- **Escape or Menu pauses**, and shows every control beside restart, finish, level, script and quit. None of those have a key of their own any more, so a slip cannot throw away a job. The help line is gone from the screen.
- **Each track has its own motor.** Drive and turn used to be two speeds for the whole machine, so a stopped track still crept forward. Turning now drags the tracks and shifts to low gear by load. See [machine.md](machine.md).
- **The bottom of the view stays clear.** Cycle timing moved from there to the left, under the load.
- **Dust is the color of the clay it comes from.** It was mostly a fixed pale tan, which the sky turned white.

## 2026-12-26: Prints come from the real tread, and dust stays put

- **Prints are pressed from the machines' own models.** The truck's tread (24 blocks a tire) and one track shoe were each unrolled into a small height map in Blender. The truck's marks used to be 14 cm too far in and 4 cm too narrow, because they were placed by eye.
- The marks texture is now 8192 x 5852, about 1 cm a pixel. Hard ground takes a faint print and soft ground a deep one. They are still paint, not dents.
- **Dust hangs where it was raised**, for 6 to 11 s in a light breeze. It used to last 2 to 3.6 s and rise all along the machine, so at a crawl it looked attached. It now starts behind the last axle or shoe to pass. The pool went from 96 to 320 puffs.
- **Tires have their own material.** They had been wearing the tracks' steel. Dirt packs the grooves of both, and the track bars are worn bright.
- **The right track was inside out.** Its mesh is a mirrored copy whose faces were never turned back, so it was lit from the wrong side. So were three small cylinder parts. The other 56 machine meshes were checked and are fine.
- **Track wheels spin.** The shader guessed what was belt by distance, and dragged parts of the wheels and frame along. Each part is now tagged in the mesh (texture channels 1 and 2), so lightmap generation must stay off for the two track meshes.
- **The sky keeps the photo's own colors.** Its color space was right. The material dimmed it to 42% and tinted the lower part orange, which turned the blue grey.

## 2026-12-26: The truck loads on the operator's left

The cab is on the machine's left, so a truck on that side is in plain view, and the boom doesn't block it. It used to stand on the right.

- Only the truck, its lane and the dig moved. The site is the same.
- The dig sits 30 cm further from the truck than a plain mirror would put it, because the boom is 37 cm right of the swing center and the bucket caught the pit's side wall.
- The usual view is now from the left too.
- The swing to the truck is about 66 degrees. Loading guides suggest about 45, which would need the truck parked further forward.
- One scripted standard job took 517 s in 9 trips, against 587 s in 11 before. The score was about the same (77.5 against 77.9), with 66% in tolerance against 68%.
- One level 5 pit took 1,002 s and scored 63.6, against 1,190 s and 56.9 before. Neither run touched the truck. The script still misses the goal there by a lot: 39% in tolerance against 80%.
- That pit also showed that a crumb of spilled dirt at the toe of a track could keep the machine from backing away. Now only ground the tracks would newly move onto can stop them.
- `ScriptRun.json` is the standard run, so older best runs no longer match the target.

The new view faces the shaded side of the machine, so there is more sky and bounced light, and softer contrast in the shadows. A light haze now starts 5 m out, in place of the "height fog is off" rule below.

## 2026-12-26: A lidar on the cab, checked against the true ground

The score uses the simulation's own ground, which no real machine has. The lidar shows what a machine could know instead, and how wrong it would be.

- It sits off the front corner of the cab roof, on the door side, leaning forward. Press photos of a retrofitted machine of this class show one there, with cameras along the roof rail. This one has the rail and lenses for looks. The cameras do nothing.
- Its figures are those of a common 128-channel scanner: 90 degrees tall, 1,024 steps a turn, 10 turns a second, 2 cm of random error per range. Only the 110 degrees facing the dig are scanned. Fixed errors, such as a mount that is slightly off, are left out.
- Unreal's scene capture renders the depth, because the dirt exists only on the graphics card and line traces miss it. The bucket, arm and banks hide what is behind them.
- Points on the machine's own metal, and within 25 cm of the bucket, are left out of the map. What it can't see keeps its last known height.
- Beams that slip between clods to the pit's hard floor are dropped. That is a flaw of the drawing, not of a sensor.
- L, or a click of the left stick, shows it in place of the cut and fill map. It never affects the score. The job report saves how it compares.

The scripted standard job that ships with the game:

| At the end of the job | True ground | By the lidar |
|---|---|---|
| Within 3 cm of the target | 66% | 48% |
| Median difference from the true ground | | 2.5 cm |
| RMS difference from the true ground | | 4.2 cm |

The lidar reads 1.0 cm high on average. The likely reason is that it sees the tops of loose crumbs, while the true scan counts dirt at the density it had before digging. During the dig the RMS difference reaches 18 cm, mostly in places the bucket has changed since they were last seen. It costs about 3% of the frame rate, measured over 40 s of digging.

## 2026-12-26: The script fills the bucket before it swings

It now goes over another lane until the bucket is 70% full, up from 40%, starts to swing while it lifts, and digs while the truck is away. On the standard job that cut the time from 720 to 587 s and gave 56% full buckets on average, in 11 trips. The score stayed about the same (77.7 before, 77.9 after): faster, but 68% in tolerance against 74%. Letting it fill past level full saved a little more time and lost accuracy. It still jams once in the second lane, and a few trips carry almost nothing.

## 2026-12-26: One grade for the whole site

A Post Process Volume named Grade sets the look: fixed exposure, a little more contrast, slightly warm highlights and cool shadows, a light vignette. Exposure is fixed so the picture doesn't pump as the view turns. The sun is warmer, and the sky is deeper overhead with warm haze low down.

The sun stands where it would on a fall afternoon in Texas, 24 to 38 degrees up, and comes from the side of the usual view. Judge the picture in Play, not in the editor's still captures, which leave out the fill light.

## 2026-12-26: The pad doesn't repeat, and the pit blends into it

Unreal's TextureVariation shuffles every dirt, grass and bank texture seen up close, and a second copy at another size and angle takes over in patches. That still showed the same hollows at an even spacing, so a blurred copy of each dirt texture is divided out, which leaves only the grain. Broad noise makes the light and dark patches instead. Any dirt layer added later needs all three. Undug soil is drawn as a closed crust, because gaps between its clods looked black. Each clod is cut from its own piece of the pad's dirt texture and keeps it as it moves. Dry dirt has almost no shine on the pad or in the pit, because glare on the pad alone made the pit look dark. Undug ground takes the pad's color, and what comes from below is darker.

## 2026-12-26: Paint follows the splash art

This replaces the plain white scheme from 2026-12-25. The boom and stick are orange with a cream panel, the body is cream, and the cab and cylinders are dark. The bucket stays black steel. `M_MachinePaint` also adds grime, heavier low down and fixed to each part, so it moves with the arm.

## 2026-12-26: Touching anything that isn't the dig fails the job

One touch of the truck, a parked machine, a fence, a cone or any other prop ends the run with no score. The report names what was touched, and failed runs never count as a best.

- Unreal's collision finds the touch. Props and the truck use their real triangles, and the excavator's parts use convex pieces. Collision never moves anything: the cylinders move the arm, and the soil solver moves the dirt.
- The machine no longer stops itself short of props and the truck. It still stops at ground, dug edges, dirt piles and the edge of the pad.
- Dirt, rocks and plants don't count as objects.
- The truck stops and waits if the machine is in its way.
- The truck parks 45 cm further out than before, clear of the counterweight while the script digs.
- The rule applies while driving to the dig too, before the clock starts.

## 2026-12-26: The truck moves under its load, and the cameras are sprung

- The truck's body sits on a spring and damper at each tire. The solver's own force on the bed moves it, so it sinks, leans toward the load and rocks when dirt lands or the truck brakes. The wheels stay down, and the bed carries the dirt with it.
- The amounts are real, so they are small: about 4 mm for a bucket and 5 cm for 25 t. Tire stiffness is from typical 23.5R25 figures. The truck's empty weight and suspension are estimates.
- The operator's camera is a head on a sprung seat, and the bucket's hangs a little looser. A steady swing or drive doesn't leave them behind, only jolts do. The view around the machine isn't sprung, because it isn't on the machine.
- The script sends the truck off when most of a bucket runs off the heap. Before, it kept loading past 9 t and lost the rest over the side.

## 2026-12-26: The dig is random too, at five levels

| Level | Area | Depth | Slope | Tolerance |
|---|---|---|---|---|
| 1 | 3.2 to 4 m by 2.4 to 3 m | 20 to 25 cm | none | 5 cm |
| 2 | 4 to 4.8 m by 2.8 to 3.4 m | 25 to 35 cm | none | 4 cm |
| 3 | 4.8 to 5.6 m by 3.2 to 4 m | 30 to 40 cm | up to 2% | 3 cm |
| 4 | 5.2 to 6 m by 3.4 to 4 m | 40 to 50 cm | 2 to 4% | 3 cm |
| 5 | 5.6 to 6.4 m by 3.6 to 4.2 m | 45 to 60 cm | 4 to 6% | 2.5 cm |

- One level sets both the dig and the start. Play begins at 1. Reaching the goal moves the next job up a level, and Page Up and Page Down (or the D-pad on the report) change it by hand. `VizDig.Level` does the same.
- Each level has 20 pits, so they come round again and there is a best run to beat. `VizDig.Job.Pit` picks one by number. 0 is the standard job.
- Par time grows with the dirt to move and the exactness asked for.
- No pit reaches further to the side than the standard job. A script run at level 5 showed that the tail hits the truck otherwise.
- The script dug the standard job unless a pit was named. Since 2026-12-28 it digs the first pit of the chosen level, the one its scores in the README are for.

## 2026-12-26: The machine starts somewhere random

Getting set up is part of the job, for a person or a future brain. Setup time is shown and saved, but isn't scored.

- The job's level sets how far: 1 is a few meters off and nearly square, 5 is anywhere on the pad, facing any way.
- `VizDig.Machine.Start` picks the place: -1 is random each time, 0 is at the dig, and any other number always gives the same place.
- Every start has room to turn and a way to drive to the dig.
- The script always starts at the dig, because it only shows the digging.

## 2026-12-26: A yard around the dig, from the same seed

The site has a building's foundation, materials, containers, parked machines and fences, all placed by `FSiteLayout` and spawned by PCG. The yard has its own random stream, so adding to it never moves older pieces. The parked machines are merged from the game's two machines.

## 2026-12-26: Loading screen

It stays up until the site is built, the soil is ready, textures and shaders are loaded, and the frame rate is steady. A step that stalls is skipped after 12 seconds. `VizDig.LoadingScreen 0` turns it off.

## 2026-12-26: The sky is a photograph

A CC0 partly cloudy sky on the sky sphere replaces Unreal's volumetric clouds. It looks more like Texas and costs less: about 8 ms of GPU time a frame in place of 9 to 10.

## 2026-12-26: The bucket has real teeth, thickness and steel

- Five teeth are solid in the solver, placed and shaped from the model. The cutting edge is 3 cm thick, and the walls are 7 cm, close to the model's 5 to 8 cm.
- Teeth are finer than the 10 cm cells, so they act on the soil by how much of a cell they fill. They rake and break the ground, but can't leave separate grooves.
- The bucket is black steel, so it stands apart from the white arm.

## 2026-12-26: The machine stands on its tracks by weight and friction

The excavator is one rigid body on four track contacts, so pushing too hard lifts or drags it. Its balance is checked against Caterpillar's lift ratings (see `machine.md`). It is a small solver written for this project, not Unreal's physics, because the arm is driven by cylinder lengths and the soil's force arrives a few frames late.

## 2026-12-26: No motion blur

Off for the whole project. The dirt also tells the renderer how it moved, or anti-aliasing smears it into streaks. That costs about 0.4 ms a frame.

## 2026-12-25: Realism comes before easy play

The machine and dirt follow published figures for a 36 t excavator and Texas clay, even where that makes the game slower. Every number and its source is in [machine.md](machine.md).

- **Speed comes from a pump budget.** The old boom speed needed 763 L/min, and the real pumps give 558. Now levers share the oil, heavy work slows the arm, and the relief valve stalls it. This replaces "speed times the strength it has left" below.
- **The arm has weight, and the swing has inertia.** The machine coasts well past where the lever is let go, so the operator has to plan the stop.
- **Ground sticks together until it is dug.** Undisturbed, a 1 m block stands. Broken up, it slumps to a slope of about 21 degrees and can take up 1.22 times the space.
- **Bucket fill is measured against loose dirt**, as bucket ratings are. It used to be against dirt as dense as the ground.
- **On a gamepad, each stick drives one track**, like the travel levers in a cab. That is harder than one stick for both, on purpose.
- Restart, finish and watch-script need a one-second hold on the gamepad, so a slip can't throw away a job.
- There is no tutorial. The controls are in [controls.md](controls.md).

## 2026-12-25: Driving effects are cheap by design

The tracks turn, tracks and tires leave marks, and driving, dumping and tipping raise dust.

- **The tracks turn in the material.** Every shoe is the same, so the shoes slide around the loop by up to one shoe (22.06 cm) and wrap unseen. The material also gets last frame's position. Without it, moving shoes blur into a smooth belt.
- **Marks go into one 2048 x 1318 texture** over the flat work area, about 1.3 cm per pixel. It is drawn into only while something drives. The ground and the live dirt read it.
- **Dust is a fixed pool of 96 soft puffs**, not a particle system, so it can't run away. It is hidden when nothing is in the air.
- `VizDig.Site.Effects 0` turns off new marks and dust, to measure them.

The marks texture and the dust pool have since grown. See the newest entry.

Limits: marks are paint, not dents, so the dirt under the tracks doesn't sink. Marks on live dirt show only near ground level, so digging removes them.

## 2026-12-25: The machine drives, so the dig can be longer than its reach

Holding Space puts the left hand on the tracks: W and S drive, A and D turn. The target is now 5.6 x 4 m and 30 cm deep, in a 9 x 7.2 m pit. It takes two positions to dig.

- **The machine starts at the far end and backs away over ground it hasn't dug**, as crews do on a long cut. The script does the same.
- The tracks won't go over ground dug more than 12 cm deep, onto piles over 35 cm, into the truck's lane, or off the flat work area. Moves that make things no worse are always allowed, so it can back out.
- The bucket has to be out of the ground to drive. The soil doesn't push back on the tracks, so dragging the bucket would look wrong.
- When the machine has stood still for 0.7 s and the bucket is clear of the lane, the truck pulls up beside it. That keeps the swing to the truck the same everywhere.
- An empty bucket may leave the area where soil is simulated. A loaded one may not.
- The machine and truck start 2.8 m further along than before. The site itself didn't change.

Limits: undug soil doesn't sink under the tracks. The truck lane stops the machine from turning more than about 20 to 25 degrees while it is beside the lane.

## 2026-12-25: A bigger pit, made affordable by letting still soil sleep

The pit went from 5 x 3.6 x 1.3 m to 6 x 9.2 x 1.8 m, and the target to 2.8 x 4.6 m, 40 cm deep. The entry above has since made both longer. That is about as much as the arm can level from one spot. The pit holds 794,880 particles, four times as many as before.

- **Only soil that is moving, or near moving steel, is simulated.** The ground is split into 40 cm blocks. A block sleeps half a second after everything in it drops below 0.1 m/s.
- **A sleeping block is a solid wall to the soil beside it.** An earlier version kept a ring of frozen soil that still pushed on its neighbors with old stress. Over several minutes, that hollowed out the ground under the dig.
- **The ground starts with the stress of its own weight**, so it doesn't settle or wake when the job begins.
- Only particles next to open space are drawn.
- The script splits the target into lanes one bucket wide, and digs the lane with the most left to cut. If the bucket gets stuck, it lifts straight out. It comes back to that lane only with an empty bucket, and gives up on it after three jams.
- The first pass in a lane cuts with the teeth down and leaves 4.5 cm. Up to two more passes with the bucket laid flat shave the rest, aiming 2.5 cm high because overlapping passes take off a little extra. Those numbers were tuned on this one job.
- The script goes over another lane before swinging to the truck if the bucket is less than 40% full. A fuller bucket spills when it is set down again. (Later raised to 70%.)
- The pit has more room on its right than the target needs, so the bucket doesn't catch the side wall.

## 2026-12-25: Grade assist is scored separately

F turns on grade assist. It works the boom so the bucket can't cut below grade, and follows the grade while the stick moves near it. Real machines offer this, and it makes the game playable with a keyboard.

- Runs with any assist keep their own best score, so they never replace an unassisted best. The report has a `grade_assist` field.
- It steers by how fast the cylinders are really moving, because soil or the end of a cylinder's travel can hold them back.

## 2026-12-25: A game for a person first, with room for a brain later

There is no autonomy planner. A person digs the job and is scored against their own best run and a scripted run. This replaces section 2.9 of the original plan.

- The score is out of 100: 70 for accuracy, 10 for not over-digging, 20 for speed. Care and speed scale with how much of the dirt was dug, so finishing early with nothing done scores nothing.
- A person decides when to stop.
- Reports record who drove. A run with any scripted time counts as the script's.
- Best runs are only compared on the same site seed and target. `Content/VizDig/Data/ScriptRun.json` is a real saved run of the script, so there is always something to beat. Replace it if the soil, target or score changes.
- Shift slows the keyboard levers to 30%. On the first, smaller job, with the script's moves played through simulated key presses, one run each scored 53 with little Shift and 69 with Shift held near grade. With smooth levers the script scored 89.
- A future brain would set the same four levers and read the same measurements as the script. Nothing has been built for it.

## 2026-12-25: Jobs are scored from the simulated ground

`GradeJob` in the level holds a target grade, scores the pit against it about eight times a second, times each load cycle, and saves a report when the job ends.

- **Ground height comes from how much soil is in each 10 cm column**, not the highest grain in it as the original plan suggested. The highest grain gave a hole of 1.37 m³ where 1.73 m³ had been removed. Counting gives 1.74 m³. The counts are smoothed over neighboring columns, which cuts cell-to-cell noise from 4.7 to 1.5 cm.
- **Walls are sharpened again after that smoothing** (added 2026-12-27). Smoothing spread a sixth of a wall's height onto the floor beside it, so a perfect 30 cm box read 5 cm high all the way round and scored 92%. Steps over about 10 cm between columns are now undone. A perfect box scores 100%, and volumes don't change. Real digs score about 1% higher at most, because what is left along their edges is real dirt.
- Soil in the bucket or in the air doesn't count as ground.
- Over-dig is kept apart from cut, so digging too deep can never hide dirt that is still too high.
- The cycle timer watches only the bucket, payload and truck, so it times a person and a script the same way. Average cycle time uses complete cycles and leaves out waiting for the truck.
- **The report is a JSON file** in `Saved/Reports`, with the site seed, soil, target, scores, every cycle and the scanned ground. Runs can be compared or scored again without the simulator.

## 2026-12-25: The scripted grade job is a script

`VizDig.Machine.Demo 3` digs the job's target in level passes. Arm kinematics turn a line for the bucket into lever moves, so machine speed, strength and limits still apply. It uses the scanned ground to pick the next lane and its depth, and to know when to stop. It is not autonomy, and nothing should call it that.

The first target (2.4 x 1.4 m, 30 cm deep) was sized to one bucket width within level reach. The goal of 80% within ±3 cm was set after seeing what this script could do there: about 85%. Most of the miss is the one-cell rim against the trench walls.

## 2026-12-25: The display follows the Nascori palette

Carbon panels, Bone text, Steel labels, and NASA Orange as the one accent. Signal Yellow means caution.

- **Grade colors break from the palette on purpose:** yellow is dirt still to cut, green is on grade, red is too deep. Orange, white and blue matched the palette but had to be explained. The dirt overlay, map, tags and gauge all use the same three.

- The display is drawn in C++ (`UJobHud`), not laid out in a widget Blueprint as `standards.md` says. It is mostly live charts, and code can be reviewed line by line. `WBP_JobHud` sets the accent, opacity, size and update rate.
- Numbers change five times a second so they can be read.

## 2026-12-25: One permanent site, built by PCG

The demo always runs on site 1001: red clay, one cut bank, a spoil pile and a job trailer. It never changes during play. PCG is the authoring tool. In the editor, select `JobSite` and press New Site, or type a seed, then save the level to make another site permanent. The console command `VizDig.Site 1234` does the same for a look.

- **Constraints first, then randomness.** `FSiteLayout` turns a seed into the pad, road, cut banks, spoil piles, soil color, sun and placed props. The truck lane, swing circle and the soil's whole area stay flat and clear.
- `PCG_JobSite` dresses the layout. Two custom nodes, Site Pieces and Site Ground, feed the engine's own grid, jitter and mesh spawner nodes.
- Only the seed is saved with the level. The ground and about 25,000 dressing instances are rebuilt from it on load, in about two seconds.
- One soil color drives the ground, the pit walls and the live dirt, so dug dirt matches the site.
- Height fog is off. It drew a dark blue strip along the horizon, and the sky atmosphere already adds haze.
- Trailer, toilet, silt fence, cones, stakes, pipes, tank and light tower are Blender models made for this project with no branding (`SourceAssets/site/build_site_props.py`).

## 2026-12-25: Dump truck is a real-class hauler with no branding

The truck is TG13730's articulated hauler from Sketchfab (CC Attribution). It replaces the blocky CC0 stand-in. Machines keep real proportions and real class figures, but carry no logos, badges or model numbers.

- It is scaled to the 25-tonne class, and the readout shows load against 25 t, pass by pass. Volvo lists 25,000 kg for the A25G. The model's bed holds about 10.5 m³ level, against about 12.1 m³ struck for the A25G in a third-party guide.
- At about 1.8 t a bucket, a full load would take about 14 passes. In a job, the truck leaves when it has no room for another bucket, by weight or by the bed's level volume. The short dig-and-dump demo sends it after two, and says so on screen.
- The bed tips to 55 degrees. Past about 56 the model's rear crossbar cuts through the bed.
- The truck backs away, tips, pulls clear and returns on a fixed straight path.

## 2026-12-25: Solver skips empty space

The truck's trip needs a soil area twice as large as before (20 x 16 m). The grid is split into blocks of 4 x 4 x 4 cells, and only blocks with soil in them are updated.

Each steel container is now a set of flat planes instead of a box, so the bed can follow the hauler's sloped floor and sides. The limit is two containers with 16 planes each.

## 2026-12-25: Soil load slows the levers

Each joint moves at lever speed times the strength it has left, so it stalls when the soil pushes back as hard as the cylinder can. This is simpler than simulating oil flow and gives the behavior people notice: slow in a heavy cut, stopped when too deep, free again on lifting out.

- Strength is 35 MPa on estimated cylinder sizes, and 140 kN.m for the swing.
- Load that helps a movement does not speed it up.
- `VizDig.Machine.Demo 2` digs too deep on purpose. `VizDig.Machine.Log 1` saves every frame's motion and loads.

## 2026-12-25: Cylinder lengths drive the excavator

Levers set cylinder speed, and each joint angle is worked out from the cylinder's length and pin positions. Rods can't come off their pins, and joints speed up and slow down through their travel as the pin geometry dictates.

- The bucket rod pins straight to the bucket's orange plates, as modeled. Real Cat machines use a four-bar linkage here, which gives more bucket travel than the 102 degrees here.
- Speeds and ramp times are estimates for a machine this size, not taken from a spec sheet.
- Keyboard and gamepad follow the ISO lever layout, except that Up on the keyboard raises the boom.
- The arm eases to a stop at the ground, the pit's sides and the edge of the simulated area, and a message says so.

## 2026-12-25: Excavator is the free "Excavator (CAT)" model from Sketchfab

The Cat 336 class is common on earthwork sites, so a Cat-style machine fits the story. The model keeps its original size, with no sensor kit. This replaces the 3dassets.dev 22t model, whose stick is fused to the boom and whose cylinders don't move.

The file has separate cab, boom, stick and bucket groups, nested in order with pivots set, and separate cylinder barrels and rods.

## 2026-12-25: Excavator is plain white with orange accents

A clean NASA-style scheme from simple material instances. The original yellow textures, and the CAT logos in them, are not imported. One model unit is one meter.

## 2026-12-25: Dirt runs on a custom GPU solver inside Unreal

The plan was a UE 5.9 plugin: a heightfield for resting ground and MPM particles (MLS-MPM with Drucker-Prager friction) for disturbed soil. What got built is particles for all of it, with resting ones put to sleep. The height map is only read back from them, for scoring and for the tracks.

- AGX Dynamics for Unreal 2.4.0 lists UE 5.6-5.8 only, and its trial terms are not published.
- NVIDIA Newton was considered and rejected because it runs as a separate process. The soil must run inside Unreal, and WSL is not used.
- Backups, in order: AGX, then a heightfield with Niagara particles labeled as a visual cheat.

Revisit if the dirt test in `soil-test.md` misses its speed, leak or volume targets.

## 2026-12-25: Soil sits behind one C++ interface

The plan was that machine and grade code would never talk to a specific solver, so a backup could be swapped in. That didn't last. The game now uses the solver's component (`USoilComponent`) directly, and only the height map type is left from the interface. Swapping solvers would take real work.

## 2026-12-25: Target hardware is an RTX 3090

Building, measuring and capture all happen on one PC: RTX 3090 24GB, i9-10900K, 32GB RAM. Published performance numbers come from this machine only.

## 2026-12-25: Unreal Engine 5.9 with Visual Studio 2022

UE 5.9 prefers MSVC 14.44.35211 or later in the 14.44 family, or 14.50.35723 or later in the 14.50 family. It bans MSVC 14.51 for memory corruption. This project uses 14.44.
