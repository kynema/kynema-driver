# Replay of a standalone Kynema-SGF turbine run

Checks the path from the driver to the fluid of Kynema-SGF: a turbine run of
Kynema-SGF alone (with Kynema-FMB inside, `TurbineKynemaFMBLine`) is repeated
with the driver, where `CoupledLine` actuators get the recorded positions and
forces from `Prescribed` modules. The forces are replayed, so this does not
test the response of the structure.

1. Run the standalone case, e.g. `act_kynema_fmb_alm` of Kynema-SGF, with a
   build that has Kynema-FMB. Add to its input

       Actuator.TurbineKynemaFMBLine.epsilon_min = 5.0 5.0 5.0
       time.plot_interval = 1
       io.outputs = actuator_src_term

   so that all force points have one epsilon (the nacelle point has its own
   otherwise) and every step has a plot file. Its actuator output has to be
   of every step (`output_interval = 1`).
2. `make_replay.py <run>/post_processing/actuator00000/T*.nc --start-step 3`
   writes the series files, the `Prescribed` inputs, `actuators.inp` and
   `prescribed.txt`. The replay starts from a checkpoint, as the record has no
   positions for the initial time.
3. Copy the input of the standalone case, replace its `Actuator.*` lines with
   `actuators.inp`, set `io.restart_file` to the checkpoint of the start step,
   and run the driver with

       kynema_driver:
         kynema_sgf_inp: replay.inp
         prescribed_inp: [<prescribed.txt>]
         num_timesteps: <steps left>

4. Compare the plot files with `amrex_fcompare`, and the sampled velocities
   with `check_replay.py <run>/.../T0.nc <replay>/.../T0v.nc`.

Expect agreement to about 1e-8 (relative), not to round-off: the standalone
turbine applies its Gaussian in the frame of each point, whose orientation
comes from Kynema-FMB in single precision, while `CoupledLine` uses the global
axes.
