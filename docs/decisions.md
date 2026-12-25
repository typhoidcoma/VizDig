# Decisions

Newest first. Each entry says what was decided, why, and what would change it.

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
