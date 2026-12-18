# Reference results

Small text results of the regression tests, one directory per test. They are
kept with the code, unlike plot files, which `KYNEMA_DRIVER_TEST_WITH_FCOMPARE`
compares with a directory outside of the repository.

`test/check_reference.py` runs a test and compares every CSV file of its
directory here with the file of the same name that the test writes. Values may
differ by `atol + rtol * |reference|` (1e-10 and 1e-8 unless the test says
otherwise), so one reference serves all platforms.

To add a test, make it write CSV files, register it in `test/CMakeLists.txt`
with `add_test_ref`, and create its reference with

    KYNEMA_DRIVER_UPDATE_REFERENCE=1 ctest -R <test>

The same command replaces the reference of an existing test after a change
that is meant to alter its results. Review the difference before committing.

| Test | Files | Content |
|---|---|---|
| `coupled-line` | `T1.csv`, `T2.csv` | Fluid state that each coupled SGF actuator samples at its points, at the start and after every step |
| `coupled-line-series` | `T1.csv`, `T2.csv` | The same, with positions and forces from series files |
| `fmb-6dof-modular`, `fmb-6dof-modular-picard` | `fmb-response.csv` | Position and orientation of the FMB nodes after every step; both tests share it, with an absolute tolerance of 1e-10 |
