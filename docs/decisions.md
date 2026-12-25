# Decisions

Newest first. Each entry says what was decided, why, and what would change it.

## 2026-12-25: Dump truck is a CC0 stand-in

The articulated dump truck from 3dassets.dev downloads without an account and has a separate bed. It is blocky and AI-generated, so replace it before any portfolio shots. "Pete- Driving Articulated Dump Truck" by TG13730 on Sketchfab (CC Attribution) is the leading replacement; it needs a Sketchfab login to download.

- `ADumpTruck` takes the bed and solid parts as boxes, so a new model needs new boxes, not new solver code.
- The bed floor is raised to 1.84 m because the wheels came through the original one.
- The arm eases to a stop at the truck.
- The bucket cylinder's travel grew from 324 to 326 cm so a full bucket sits closer to level.

## 2026-12-25: Soil load slows the levers

Each joint moves at lever speed times the strength it has left, so it stalls when the soil pushes back as hard as the cylinder can. This is simpler than simulating oil flow and gives the behavior people notice: slow in a heavy cut, stopped when too deep, free again on lifting out.

- Strength is 35 MPa on estimated cylinder sizes, and 140 kN.m for the swing.
- Load that helps a movement does not speed it up.
- `VizDig.Machine.Demo 2` digs too deep on purpose. `VizDig.Machine.Log 1` saves every frame's motion and loads.

## 2026-12-25: Cylinder lengths drive the excavator

Levers set cylinder speed, and each joint angle is worked out from the cylinder's length and pin positions. Rods can't come off their pins, and joints speed up and slow down through their travel as the pin geometry dictates.

- The bucket rod pins straight to the bucket's orange plates, as modeled. Real Cat machines use a four-bar linkage here, which gives more bucket travel than our 102 degrees.
- Speeds and ramp times are estimates for a machine this size, not taken from a spec sheet.
- Keyboard and gamepad follow the ISO lever layout, except that Up on the keyboard raises the boom.
- The arm eases to a stop at the ground, the pit's sides and the edge of the simulated area, and a message says so.

## 2026-12-25: Excavator is the free "Excavator (CAT)" model from Sketchfab

The Cat 336 class is common on earthwork sites, so a Cat-style machine fits the story. We keep the model at its original size and add no sensor kit. This replaces the 3dassets.dev 22t model, whose stick is fused to the boom and whose cylinders don't move.

The file has separate cab, boom, stick and bucket groups, nested in order with pivots set, and separate cylinder barrels and rods.

## 2026-12-25: Excavator is plain white with orange accents

A clean NASA-style scheme from simple material instances. The original yellow textures, and the CAT logos in them, are not imported. One model unit is one meter.

## 2026-12-25: Dirt runs on our own GPU solver inside Unreal

The soil is a UE 5.9 plugin: a heightfield for resting ground and MPM particles (MLS-MPM with Drucker-Prager friction) for disturbed soil.

- AGX Dynamics for Unreal 2.4.0 lists UE 5.6-5.8 only, and its trial terms are not published.
- NVIDIA Newton was considered and rejected because it runs as a separate process. The soil must run inside Unreal, and WSL is not used.
- Backups, in order: AGX, then a heightfield with Niagara particles labeled as a visual cheat.

Revisit if the dirt test in `soil-test.md` misses its speed, leak or volume targets.

## 2026-12-25: Soil sits behind one C++ interface

Machine, grade and planner code never talk to a specific solver. This lets us swap to a backup without rewriting them.

## 2026-12-25: Target hardware is an RTX 3090

Building, measuring and capture all happen on one PC: RTX 3090 24GB, i9-10900K, 32GB RAM. Published performance numbers come from this machine only.

## 2026-12-25: Unreal Engine 5.9 with Visual Studio 2022

UE 5.9 prefers MSVC 14.44.35211 or later in the 14.44 family, or 14.50.35723 or later in the 14.50 family. It bans MSVC 14.51 for memory corruption. We use 14.44.
