"""Opens a VizDig sensor recording, checks that it is complete, and draws one moment of it.

    python Tools/read_recording.py Saved/Recordings/<run> [--time 60] [--out overview.png]

Needs numpy, pillow and matplotlib. To use a recording in other code, import Recording.
"""
import argparse
import csv
import json
import pathlib

import numpy as np


def rotation(q):
    """Turns a vector from the inner frame to the outer one. The quaternion is x, y, z, w."""
    x, y, z, w = q
    return np.array([
        [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
        [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
        [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def pose(position, quaternion):
    out = np.eye(4)
    out[:3, :3] = rotation(quaternion)
    out[:3, 3] = position
    return out


class Recording:
    def __init__(self, folder):
        self.folder = pathlib.Path(folder)
        self.run = json.loads((self.folder / "run.json").read_text(encoding="utf-8-sig"))
        with open(self.folder / "state.csv", newline="") as file:
            rows = csv.reader(file)
            names = next(rows)
            values = np.array([[float(v) for v in row] for row in rows])
        self.state = {name: values[:, i] for i, name in enumerate(names)}
        with open(self.folder / "index.csv", newline="") as file:
            self.index = [dict(row, time_s=float(row["time_s"]), sensor=int(row["sensor"])) for row in csv.DictReader(file)]

    def files(self, kind, sensor=0):
        return [row for row in self.index if row["kind"] == kind and row["sensor"] == sensor]

    def nearest(self, kind, time, sensor=0):
        return min(self.files(kind, sensor), key=lambda row: abs(row["time_s"] - time), default=None)

    def load(self, row):
        path = self.folder / row["file"]
        if path.suffix == ".npy":
            data = np.load(path)
            if row["kind"] == "lidar" and data.dtype == np.int16:
                # Saved in whole steps. The last column is what was hit, not a length.
                data = data.astype(np.float32)
                data[:, :3] *= self.run["lidar_step_m"]
            return data
        from PIL import Image
        return np.asarray(Image.open(path))

    def machine(self, time, which="measured"):
        """The machine's place at a time, as a 4 x 4 matrix, and its swing in degrees. which is "measured" or "true"."""
        i = int(np.argmin(np.abs(self.state["time_s"] - time)))
        at = lambda name: self.state[f"{which}_{name}"][i]
        return pose([at("x_m"), at("y_m"), at("z_m")], [at("qx"), at("qy"), at("qz"), at("qw")]), at("swing_deg")

    def sensor(self, kind, number, time, which="measured"):
        """Where a sensor was. kind is "lidars" or "cameras"."""
        machine, swing = self.machine(time, which)
        half = np.radians(swing) / 2
        turn = pose([0, 0, 0], [0, 0, np.sin(half), np.cos(half)])
        part = lambda p: pose(p["position_m"], p["rotation_xyzw"])
        house = machine @ part(self.run["house_on_machine_at_zero_swing"]) @ turn
        this = self.run[kind][number]
        if this["on"] == "house":
            return house @ part(this["mount"])
        half = np.radians(self.state[f"{which}_boom_deg"][int(np.argmin(np.abs(self.state["time_s"] - time)))]) / 2
        return house @ part(self.run["boom_on_house_at_zero"]) @ pose([0, 0, 0], [np.sin(half), 0, 0, np.cos(half)]) @ part(this["mount"])

    def camera_points(self, number, time, which="measured"):
        """Every pixel of the nearest picture as a point in the pit's frame, with its distance in meters, color and label."""
        row = self.nearest("depth_cm", time, number)
        depth = self.load(row) / 100.0
        color = self.load(self.nearest("camera", row["time_s"], number))
        label = self.load(self.nearest("label", row["time_s"], number))
        height, width = depth.shape
        focal = self.run["cameras"][number]["focal_px"]
        y, z = np.meshgrid((np.arange(width) + 0.5 - width / 2) / focal, (height / 2 - np.arange(height) - 0.5) / focal)
        points = np.stack([depth, depth * y, depth * z, np.ones_like(depth)], axis=-1) @ self.sensor("cameras", number, row["time_s"], which).T
        return points[..., :3], depth, color, label

    def check(self):
        """Returns a list of what is wrong. Empty is good."""
        wrong = [f"missing {row['file']}" for row in self.index if not (self.folder / row["file"]).is_file()]
        if np.any(np.diff(self.state["time_s"]) <= 0):
            wrong.append("time goes backward in state.csv")
        shape = (self.run["map"]["rows_y"], self.run["map"]["columns_x"])
        for kind in ("true_map", "sensed_map", "map_source"):
            for row in self.files(kind):
                if (self.folder / row["file"]).is_file() and self.load(row).shape != shape:
                    wrong.append(f"{row['file']} is not {shape}")
        return wrong


def draw(recording, time, out):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    figure, axes = plt.subplots(2, 3, figsize=(18, 9), constrained_layout=True)
    axes = axes.ravel()
    grid = recording.run["map"]
    x0, y0 = grid["origin_m"]
    extent = [x0, x0 + grid["columns_x"] * grid["cell_m"], y0, y0 + grid["rows_y"] * grid["cell_m"]]
    true = recording.nearest("true_map", time)
    truth, sensed = recording.load(true), recording.load(recording.nearest("sensed_map", true["time_s"]))
    for axis, title, values, colors, low, high in (
            (axes[0], "True ground (cm)", 100 * truth, "viridis", None, None),
            (axes[1], "Sensed minus true (cm)", 100 * (sensed - truth), "RdBu_r", -20, 20)):
        shown = axis.imshow(values, origin="lower", extent=extent, cmap=colors, vmin=low, vmax=high)
        figure.colorbar(shown, ax=axis)
        axis.set_title(title)
    axes[2].set_title("Lidar from above: ground and machine")
    for number in range(len(recording.run["lidars"])):
        row = recording.nearest("lidar", time, number)
        if row:
            points = recording.load(row)
            for hit, color in ((0, "#8a5a3c"), (1, "#ff7a1a")):
                some = points[points[:, 3] == hit]
                axes[2].scatter(some[:, 0], some[:, 1], s=0.2, c=color)
    axes[2].set_xlim(extent[0] - 2, extent[1] + 2)
    axes[2].set_ylim(extent[2] - 2, extent[3] + 2)
    axes[2].set_aspect("equal")
    if recording.files("camera"):
        points, depth, color, label = recording.camera_points(0, time)
        axes[3].imshow(color)
        axes[3].set_title("Camera")
        axes[4].imshow(label, vmin=0, vmax=3, cmap="tab10", interpolation="nearest")
        axes[4].set_title("Labels: " + ", ".join(recording.run["camera_labels"]))
        # The camera's dirt laid over the lidar's ground, from the side. They only line up if every mount and pose is right.
        dirt = points[(label == 1) & (np.abs(points[..., 1]) < 0.3)]
        row = recording.nearest("lidar", recording.nearest("depth_cm", time)["time_s"])
        hits = recording.load(row)
        hits = hits[(hits[:, 3] == 0) & (np.abs(hits[:, 1]) < 0.3)]
        axes[5].scatter(dirt[:, 0], dirt[:, 2], s=0.5, c="#4a90d9", label="camera depth")
        axes[5].scatter(hits[:, 0], hits[:, 2], s=1.5, c="#d0312d", label="lidar")
        axes[5].set_xlim(extent[0], extent[1])
        axes[5].set_ylim(-2, 1.5)
        axes[5].legend()
        axes[5].set_title("Slice along the pit's middle, from the side (m)")
    figure.savefig(out, dpi=100)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder")
    parser.add_argument("--time", type=float, help="seconds, default is the middle of the run")
    parser.add_argument("--out", default="overview.png")
    asked = parser.parse_args()
    recording = Recording(asked.folder)
    times = recording.state["time_s"]
    kinds = {}
    for row in recording.index:
        name = f"{row['kind']} {row['sensor']}"
        kinds[name] = kinds.get(name, 0) + 1
    print(f"{times[-1] - times[0]:.0f} s, {len(times)} rows of state")
    for name, count in sorted(kinds.items()):
        print(f"  {name}: {count}")
    wrong = recording.check()
    print("Complete." if not wrong else "\n".join(wrong[:20]))
    draw(recording, asked.time if asked.time is not None else times[len(times) // 2], asked.out)
    print(f"Drew {asked.out}")
    return 1 if wrong else 0


if __name__ == "__main__":
    raise SystemExit(main())
