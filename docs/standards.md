# Project standards

## Folders

| Path | Holds |
|---|---|
| `Source/VizDig/` | Game code: machine, grade, planner, UI data |
| `Plugins/VizDigSoil/` | Soil solver, shaders and the soil interface |
| `Content/VizDig/Core` | Game mode, input, cameras |
| `Content/VizDig/Machine` | Excavator and truck |
| `Content/VizDig/Site` | Terrain, props, PCG graphs |
| `Content/VizDig/Soil` | Soil materials and effects |
| `Content/VizDig/UI` | Widgets |
| `Content/VizDig/Cinematics` | Sequences and capture settings |
| `Content/VizDig/Data` | Soil, site and machine presets |
| `docs/` | Decisions, provenance, test results |

## Asset names

`Prefix_Subject_Variant`, in PascalCase. Example: `T_BenchClay_N`.

| Type | Prefix | Type | Prefix |
|---|---|---|---|
| Static mesh | `SM_` | Blueprint | `BP_` |
| Skeletal mesh | `SK_` | Widget | `WBP_` |
| Material | `M_` | PCG graph | `PCG_` |
| Material instance | `MI_` | Data Asset | `DA_` |
| Texture | `T_` | Niagara system | `NS_` |
| Level | `L_` | Level sequence | `LS_` |
| Font face | `FF_` | Render target | `RT_` |

Texture suffixes: `_BC` base color, `_N` normal, `_ORM` occlusion/roughness/metallic, `_H` height.

## Units

- Unreal scene units are centimeters. Soil and machine data use SI units, with the unit in the property name or metadata.
- Convert once, at the boundary between solver and scene.

## Import rules

- Real-world scale, pivots at the joint for moving parts and at ground center for props.
- Only base color textures use sRGB.
- Nanite on for static dressing. Off for moving machine parts until measured.
- Log every third-party asset in `provenance.md` before importing it.

## Code

- C++ for the solver, IK, planner, evaluation and the job display. Blueprint for scene wiring and UI style.
- Commit before any agent edit to `.uasset` or `.umap` files, since they can't be reverted line by line.
