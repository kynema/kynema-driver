#!/usr/bin/env python3
"""Compare the fluid velocity that the replay sampled at the velocity points of
a turbine with the one in the record of the standalone run."""
import argparse
import sys
from pathlib import Path

import netCDF4
import numpy as np


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("standalone", type=Path, help="e.g. .../T0.nc")
    parser.add_argument("replay", type=Path, help="e.g. .../T0v.nc")
    parser.add_argument("--tolerance", type=float, default=1e-6,
                        help="largest velocity difference allowed [m/s]")
    args = parser.parse_args()

    with netCDF4.Dataset(args.standalone) as a, netCDF4.Dataset(args.replay) as b:
        (record,) = a.groups.values()
        (replay,) = b.groups.values()
        times = np.array(record["time"][:])
        worst = 0.0
        for i, time in enumerate(np.array(replay["time"][:])):
            k = int(np.argmin(np.abs(times - time)))
            if abs(times[k] - time) > 1e-9:
                sys.exit(f"No record at time {time}")
            if np.abs(record["vel_xyz"][k] - replay["xyz"][i]).max() > 0.0:
                sys.exit(f"Velocity points differ at time {time}")
            difference = np.abs(record["vel"][k] - replay["velocity"][i]).max()
            print(f"time {time:.6g}: largest velocity difference {difference:.3e}")
            worst = max(worst, float(difference))
    if worst > args.tolerance:
        sys.exit(f"Largest difference {worst:.3e} exceeds {args.tolerance:.1e}")
    print(f"Largest difference {worst:.3e}")


if __name__ == "__main__":
    main()
