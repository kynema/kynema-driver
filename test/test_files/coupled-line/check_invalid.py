import json
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    sgf = Path("coupled-line.inp").read_text()
    load = {"point": 0, "start_step": 1, "force": [1.0, 0.0, 0.0]}
    good = {
        "target_sgf": "T1",
        "positions": [[6.0, 7.0, 8.0], [6.0, 8.0, 8.0], [6.0, 9.0, 8.0]],
        "loads": [load],
    }
    both = [good, dict(good, target_sgf="T2", positions=good["positions"][:2])]
    cases = [
        ([good], "Module preparation stalled; waiting for Kynema-SGF"),
        ([good, good], "Only one prescribed module is allowed per SGF actuator"),
        ([dict(good, target_fmb=1)], "either target_fmb or target_sgf"),
        (both + [dict(good, target_sgf="T3")], "not a coupled actuator: T3"),
        ([dict(good, positions=good["positions"][:2])], "one position per"),
        ([dict(good, loads=[dict(load, point=3)])], "point is out of range"),
        (
            [dict(good, loads=[dict(load, force=[0.0] * 6)])],
            "component count does not match the target",
        ),
        (
            [dict(good, positions=[[6.0, 7.0, 15.0]] * 3)],
            "outside of its bounding box",
        ),
    ]
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        (work / "sgf.inp").write_text(sgf)
        for inputs, message in cases:
            files = [f"prescribed-{i}.yaml" for i in range(len(inputs))]
            for name, data in zip(files, inputs):
                (work / name).write_text(json.dumps(data))
            config = {
                "kynema_sgf_inp": "sgf.inp",
                "prescribed_inp": files,
                "num_timesteps": 1,
            }
            (work / "driver.yaml").write_text(
                json.dumps({"kynema_driver": config})
            )
            result = subprocess.run(
                sys.argv[1:] + ["driver.yaml"],
                cwd=work, capture_output=True, text=True, timeout=60,
            )
            if result.returncode == 0 or message not in result.stdout + result.stderr:
                raise AssertionError(
                    f"Expected explicit failure '{message}':\n"
                    f"{result.stdout}\n{result.stderr}"
                )
    print(f"Verified {len(cases)} invalid actuator inputs are rejected")


if __name__ == "__main__":
    main()
