#!/usr/bin/env python3
"""Turn the actuator output of a standalone Kynema-SGF turbine run into the
inputs of a replay with the driver: Kynema-SGF with CoupledLine actuators
that get the recorded positions and forces from Prescribed modules.

Every turbine becomes two actuators. <label> has the force points and their
forces. <label>v has the velocity points and no force: its output holds the
fluid velocity that the driver run samples there, to compare with the record.

The standalone run has to write the actuator output at every step, and all its
force points need the same isotropic epsilon, which CoupledLine takes as one
value. The replay starts from a checkpoint of the standalone run, as the
record has no positions for the initial time.

Record k of the output, at time t_k, holds the positions at t_k and the forces
that the fluid got in the step to t_k: those of t_(k-1), on the fluid and per
unit density. The velocity points and velocities of record k are those
of t_k. So the series gets the force of the fluid on the actuator at
t_(k-1) as minus that record, with CoupledLine.density = 1.
"""
import argparse
import json
from pathlib import Path

import netCDF4
import numpy as np

CUTOFF = 4.0  # gaussian3d_cutoff() of Kynema-SGF, in epsilon


def read_turbine(path):
    with netCDF4.Dataset(path) as data:
        (label,) = data.groups
        group = data[label]
        out = {name: np.array(group[name][:], dtype=float) for name in (
            "time", "xyz", "force", "epsilon", "vel_xyz", "vel")}
        out["label"] = label
        out["radius"] = 0.5 * float(np.atleast_1d(group.rotor_diameter)[0])
        out["hub_height"] = float(np.atleast_1d(group.hub_height)[0])
        out["base"] = np.array(group.base_location, dtype=float)
    return out


def series(times, positions, forces):
    return {
        "times": [float(t) for t in times],
        "positions": positions.tolist(),
        "forces": forces.tolist(),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("outputs", nargs="+", type=Path,
                        help="actuator NetCDF files of the standalone run")
    parser.add_argument("--start-step", type=int, required=True,
                        help="step of the checkpoint the replay starts from")
    parser.add_argument("--directory", type=Path, default=Path("."))
    args = parser.parse_args()

    lines = []
    labels = []
    prescribed = []
    for path in args.outputs:
        turbine = read_turbine(path)
        label = turbine["label"]
        time = turbine["time"]
        steps = len(time)
        first = args.start_step - 1  # record of the start time
        if first < 0 or first + 1 >= steps:
            raise SystemExit(f"{path}: no records after step {args.start_step}")
        if np.any(np.abs(np.diff(np.round(np.diff(time) / (time[1] - time[0]), 9)))):
            raise SystemExit(f"{path}: the output is not of every step")
        epsilon = turbine["epsilon"]
        if np.ptp(epsilon) > 1e-12 * epsilon.max():
            raise SystemExit(
                f"{path}: epsilon differs between points or directions "
                f"({epsilon.min()} to {epsilon.max()})")

        # Forces of the time of record k are in record k + 1; the last entry
        # repeats the one before, and no step uses it
        entries = range(first, steps)
        force = np.array([-turbine["force"][min(k + 1, steps - 1)]
                          for k in entries])
        # Velocity points and velocities of a record are of its own time
        vel_xyz = turbine["vel_xyz"][first:]
        files = {
            label: series(time[first:], turbine["xyz"][first:], force),
            label + "v": series(time[first:], vel_xyz,
                                np.zeros_like(vel_xyz)),
        }
        for name, data in files.items():
            (args.directory / f"{name}-series.json").write_text(json.dumps(data))
            (args.directory / f"{name}.yaml").write_text(
                f"target_sgf: {name}\nseries: {name}-series.json\n")
            prescribed.append(f"{name}.yaml")
            labels.append(name)

        # The region of the standalone turbine (utils::read_inputs and
        # init_epsilon), so that the same cells get the force
        base, radius = turbine["base"], turbine["radius"]
        reach = 1.25 * radius + CUTOFF * epsilon.max()
        lo = base - reach
        hi = base + reach + np.array([0.0, 0.0, turbine["hub_height"]])
        fmt = lambda v: " ".join(repr(float(x)) for x in v)
        points = vel_xyz.reshape(-1, 3)
        lines += [
            f"Actuator.{label}.num_points = {turbine['xyz'].shape[1]}",
            f"Actuator.{label}.epsilon = {float(epsilon.max())!r}",
            f"Actuator.{label}.bounding_box_lo = {fmt(lo)}",
            f"Actuator.{label}.bounding_box_hi = {fmt(hi)}",
            f"Actuator.{label}v.num_points = {turbine['vel_xyz'].shape[1]}",
            f"Actuator.{label}v.epsilon = {float(epsilon.max())!r}",
            f"Actuator.{label}v.bounding_box_lo = {fmt(points.min(0) - 1.0)}",
            f"Actuator.{label}v.bounding_box_hi = {fmt(points.max(0) + 1.0)}",
        ]

    header = [
        "Actuator.labels = " + " ".join(labels),
        "Actuator.type = CoupledLine",
        "Actuator.CoupledLine.density = 1.0",
        "Actuator.CoupledLine.output_interval = 1",
    ]
    (args.directory / "actuators.inp").write_text("\n".join(header + lines) + "\n")
    (args.directory / "prescribed.txt").write_text(", ".join(prescribed) + "\n")
    print("Actuators:", " ".join(labels))


if __name__ == "__main__":
    main()
