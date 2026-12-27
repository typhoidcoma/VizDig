# Credits and sources

## Models, textures and fonts

Log each third-party asset here before importing it. Confirm the license on the source page and keep the date you checked it.

| Asset | Source | Author | License | Date checked | Used in |
|---|---|---|---|---|---|
| Excavator (CAT) | https://sketchfab.com/3d-models/excavator-cat-5f195244108c46e495a1e78040f02f7e | sarvesh903 | CC Attribution 4.0 (credit required) | 2026-12-25 | `Content/VizDig/Machine/Excavator`, repainted; original textures not used |
| Articulated dump truck ("Pete- Driving Articulated Dump Truck") | https://sketchfab.com/3d-models/79edce3312424b5995d6a674f9bbd7b6 | TG13730 | CC Attribution 4.0 (credit required) | 2026-12-25 | `Content/VizDig/Machine/Truck`, repainted and scaled; model badges, driver and landscape removed; original textures not used |
| brown_mud_dry | https://polyhaven.com/a/brown_mud_dry | Rob Tuytel | CC0 | 2026-12-25 | `Content/VizDig/Site`, ground texture |
| dirt | https://polyhaven.com/a/dirt | Charlotte Baglioni | CC0 | 2026-12-25 | `Content/VizDig/Site`, ground texture |
| excavated_soil_wall | https://polyhaven.com/a/excavated_soil_wall | Amal Kumar | CC0 | 2026-12-25 | `Content/VizDig/Site`, ground texture |
| grass_path_3 | https://polyhaven.com/a/grass_path_3 | Rob Tuytel | CC0 | 2026-12-25 | `Content/VizDig/Site`, ground texture |
| namaqualand_rocks_01 | https://polyhaven.com/a/namaqualand_rocks_01 | Greg Zaal, Jenelle van Heerden | CC0 | 2026-12-25 | `Content/VizDig/Site`, rocks |
| namaqualand_boulder_03 | https://polyhaven.com/a/namaqualand_boulder_03 | Jenelle van Heerden, Dario Barresi | CC0 | 2026-12-25 | `Content/VizDig/Site`, boulders |
| shrub_02 | https://polyhaven.com/a/shrub_02 | Rico Cilliers | CC0 | 2026-12-25 | `Content/VizDig/Site`, brush |
| wild_rooibos_bush | https://polyhaven.com/a/wild_rooibos_bush | James Ray Cock, Jenelle van Heerden | CC0 | 2026-12-25 | `Content/VizDig/Site`, low brush |
| grass_medium_01 | https://polyhaven.com/a/grass_medium_01 | Rob Tuytel, Rico Cilliers | CC0 | 2026-12-25 | `Content/VizDig/Site`, grass patches |
| grass_medium_02 | https://polyhaven.com/a/grass_medium_02 | Rico Cilliers | CC0 | 2026-12-25 | `Content/VizDig/Site`, grass patches |
| modular_electricity_poles | https://polyhaven.com/a/modular_electricity_poles | James Ray Cock | CC0 | 2026-12-25 | `Content/VizDig/Site`, power poles |
| concrete_road_barrier_02 | https://polyhaven.com/a/concrete_road_barrier_02 | Amal Kumar | CC0 | 2026-12-25 | `Content/VizDig/Site`, barriers |
| JetBrains Mono Bold | https://github.com/JetBrains/JetBrainsMono | The JetBrains Mono Project Authors | SIL OFL 1.1 | 2026-12-25 | `Content/VizDig/UI/Fonts`, numbers in the display |
| modular_chainlink_fence | https://polyhaven.com/a/modular_chainlink_fence | James Ray Cock, Amal Kumar | CC0 | 2026-12-26 | `Content/VizDig/Site`, fence posts |
| cement_bag | https://polyhaven.com/a/cement_bag | PierreB3D | CC0 | 2026-12-26 | `Content/VizDig/Site`, cement pallet |
| portable_generator | https://polyhaven.com/a/portable_generator | James Ray Cock | CC0 | 2026-12-26 | `Content/VizDig/Site`, generator |
| barrel_03 | https://polyhaven.com/a/barrel_03 | Serhii Khromov | CC0 | 2026-12-26 | `Content/VizDig/Site`, drums |
| old_tyre | https://polyhaven.com/a/old_tyre | MP | CC0 | 2026-12-26 | `Content/VizDig/Site`, tires |
| kloofendal_48d_partly_cloudy_puresky | https://polyhaven.com/a/kloofendal_48d_partly_cloudy_puresky | Greg Zaal, Jarod Guest | CC0 | 2026-12-26 | `Content/VizDig/Site`, sky |
| VizDig logo and splash | Supplied by the project owner; copies in `SourceAssets/brand` | Supplied by the project owner | Project artwork | 2026-12-26 | `Content/VizDig/UI`, loading screen, README banner |
| Parked excavator and truck | Merged from the two machines at the top of this table | sarvesh903; TG13730 | CC Attribution 4.0 (credit required) | 2026-12-26 | `Content/VizDig/Site/Meshes` |

## Methods

The code for these was written for this project. None of it comes from the authors' releases.

| Used for | Source |
|---|---|
| Moving the soil particles | Hu, Fang, Ge, Qu, Zhu, Pradhana, Jiang. [A moving least squares material point method with displacement discontinuity and two-way rigid body coupling](https://doi.org/10.1145/3197517.3201293). ACM Transactions on Graphics 37(4), 2018 |
| Soil friction | Klár, Gast, Pradhana, Fu, Schroeder, Jiang, Teran. [Drucker-Prager elastoplasticity for sand animation](https://doi.org/10.1145/2897824.2925906). ACM Transactions on Graphics 35(4), 2016 |
| Ground that remembers being pressed | Krenn, Hirzinger. [SCM: A Soil Contact Model for Multi-Body System Simulations](https://elib.dlr.de/60535/). ISTVS European conference, Bremen, 2009. Also described in the [Project Chrono manual](https://api.projectchrono.org/vehicle_terrain.html) |
| How far tracks sink | M. G. Bekker. *Introduction to Terrain-Vehicle Systems*. University of Michigan Press, 1969. Our soil values were entered from memory and still need checking against a book |
| Turning resistance of tracks, digging force check | Standard textbook formulas. J. Y. Wong's *Theory of Ground Vehicles* (Wiley) covers tracked vehicles |

## Borrowed code

| Code | Author | License | Used in |
|---|---|---|---|
| [lowbias32](https://github.com/skeeto/hash-prospector), an integer hash | Chris Wellons | Unlicense (public domain) | `SoilClods.usf`, random shapes for the dirt clods |

## Machine and soil data

The spec sheets and tables are listed under [Sources in machine.md](machine.md#sources).

## Tools

Unreal Engine 5.9 by Epic Games, with its PCG, Procedural Mesh and TextureVariation features. The site props built for this project were made in Blender.
