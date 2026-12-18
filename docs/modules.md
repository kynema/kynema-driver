# Module selection and execution

The driver coordinator is `driver::Simulation` in `src/Simulation.h`.
The shared module interface is `driver::Module` in `src/Module.h`. It does not
depend on MPI. Pass a communicator separately when registering a module;
`Simulation` keeps it and the module's timing data alongside the module.
Use `register_module()` to register a constructed module or construct a Tioga
adapter, and `register_module_no_tioga()` to construct a module without Tioga.
The driver calls each unfinished module's `prepare()` again after exchanging
initialization JSON. A module that still needs data returns its current stage
unchanged. Preparation ends when all ranks report completion, or fails if no
module or exchange makes progress. The driver still coordinates the CFD mesh
and overset exchange dependencies across ranks.
Every module implements `reset_states()`, called before advancing subsequent
nonlinear iterations. SGF and UGF implement this hook as a no-op. SGF saves no
state: every iteration advances from its old state, which stays available until
the next timestep starts, and the latest solution is the estimate of the new
state.
Driver module adapters live in `src/modules/`. SGF owns its Tioga bridge in
`src/overset/SGFTiogaIface.H`. Standalone SGF leaves this bridge off by default.
The driver requests SGF's `Tioga` package component when SGF is enabled.
For a manual build, install SGF with `-DKYNEMA_SGF_ENABLE_TIOGA=ON` and
`-DKYNEMA_SGF_ENABLE_MPI=ON` before configuring the driver. The Kynema Manager
Spack recipe selects `kynema-sgf+tioga` automatically when building the driver.
Include driver headers with their `src/` paths to distinguish the driver's
`Simulation.h` from the UGF library header of the same name.

Select modules in the `kynema_driver` YAML mapping. Existing SGF and UGF
configuration keys remain supported. FMB accepts either one input filename or
a list:

```yaml
kynema_driver:
  kynema_fmb_inp:
    - structure-a.yaml
    - structure-b.yaml
  fmb_procs: [1, 2]
  num_timesteps: 40
  nonlinear_iterations: 2
  additional_picard_iterations:
    fmb: [1, 0]
```

Input filenames are resolved relative to the working directory. SGF uses
`kynema_sgf_inp`; UGF uses `kynema_ugf_inp` and optionally `ugf_procs`. The
UGF list also accepts the existing `base_input_file`, `replace`, and `logfile`
mapping form. Module keys may be combined in one input file.

`additional_picard_iterations` is an optional mapping with keys `sgf`, `ugf`,
`fmb`, and `prescribed`. Each value is a list of nonnegative counts, one per
instance in input order (`sgf` has one entry; `prescribed` is indexed by its
target FMB instance, using zero where no prescribed module exists, and does
not cover prescribed modules for SGF actuators). Omitted
types default to zero. The former scalar form is no longer accepted.
After the shared nonlinear iterations, an overset solution exchange occurs if
any module has corrections. Each selected module then performs its own
corrections without further JSON or overset exchange. FMB resets and advances
once per correction, then refreshes its outputs. UGF calls each realm's
`nonlinear_iterations(count)` once. SGF repeats its timestep `count` times, as
in the shared nonlinear iterations (Godunov scheme only; with a prescribed
velocity it does nothing). The prescribed correction hook is a no-op.
Finalization still occurs once per timestep.

Run with MPI, optionally specifying the number of ranks for each module type:

```sh
mpiexec -n 4 kynema_driver --fmb 3 input.yaml
```

The options are `--sgf`, `--ugf`, and `--fmb`. Each selected type defaults
to all ranks. SGF uses ranks starting at zero; UGF and FMB each use a
contiguous range ending at the last rank. Different types may overlap.
Instances of the same type partition its range. If `ugf_procs` or `fmb_procs`
is supplied, its positive counts must sum to the rank count for that type;
otherwise ranks are divided as evenly as possible.

CMake options `KYNEMA_DRIVER_ENABLE_SGF` and `KYNEMA_DRIVER_ENABLE_UGF`
default to ON; `KYNEMA_DRIVER_ENABLE_FMB` defaults to OFF. Set an option to
OFF to build without that module's driver dependency, or enable FMB and
provide `KynemaFMB_DIR` to use it. Tioga and MPI remain driver dependencies.
A YAML file selecting a module disabled in the build is an error.

FMB's `GeneralStructureInterface` builds without a driver checkout or headers.
The driver-side [ModuleAdapter](../src/modules/ModuleAdapter.h) template implements
`driver::Module` for native modules that expose the matching lifecycle methods.
Its traits select the timestep policy and map native preparation onto the
driver's preparation stages. The adapter forwards the same JSON hooks for
every native module. A module can return JSON `null` to send nothing or leave
a receive hook empty to ignore data it doesn't use. The driver skips null
payloads during both initialization and timestepping.
[KynemaFMB.h](../src/modules/KynemaFMB.h)
declares a fixed timestep and reports completion when FMB's `prepare()` returns.
FMB has no direct MPI dependency. A parallel
NetCDF or HDF5 installation may still bring in MPI; standalone FMB can use the
serial versions.
SGF and UGF use the same lifecycle adapter through
[CfdModuleAdapter](../src/modules/CfdModuleAdapter.h), which also forwards
their overset hooks. SGF owns its native interface,
`kynema_sgf::ModuleInterface` in `src/ModuleInterface.H` of its repository;
[KynemaSGF.h](../src/modules/KynemaSGF.h) only maps its preparation calls onto
the driver's mesh and exchange stages. UGF still uses a temporary driver-side
interface that translates native solver calls. The
[UGF](../src/modules/KynemaUGF.cpp) shim documents which calls should move
behind a native API before it can be removed.
Like any other module, SGF and UGF can be sources or targets in
`Simulation::connect_modules()` for initialization or timestep JSON. Use
the module reference returned by Tioga-backed `register_module()` to wire
these connections before initialization, on matching MPI rank sets. These
connections are independent of Tioga overset exchange. The SGF and UGF hooks
currently return `null` or ignore incoming JSON; neither solver defines
coupling payloads yet.
FMB, SGF and the driver use `nlohmann_json` for the shared JSON interface.

Modules execute in the same timestep loop. Overset hooks are optional no-ops in
`Module`; only CFD modules opt in with `is_cfd()` and implement them.
CFD modules use `is_background_only()` to select background-only connectivity;
other CFD modules are generic. Kynema-SGF is a background-only CFD module whereas
Kynema-UGF is a generic CFD module because it can take on a near-body or background
role in an overset simulation. Non-CFD modules are neither category.
Overset activates only with at least two CFD modules or instances, counted
once per module communicator, regardless of rank count or non-CFD modules.
Connectivity and overset exchange skip non-CFD modules. SGF/UGF still run their
pre-advance preparation when overset is disabled.
FMB currently runs alongside the other modules but does not yet exchange forces
or displacements with them.

## JSON connections

`Simulation::connect_modules(source, target, phase)` connects two modules that
run on the same ranks. A module may have several sources and then gets one
message from each, so a target must accept messages that cover only part of its
data. The phase selects when the connection delivers:

| Phase | Data | Delivery |
| --- | --- | --- |
| `initialization` | `initialization_data()` | once, during preparation |
| `timestep` (default) | `outputs()` | after every nonlinear iteration but the last, for the next iteration |
| `end_of_step` | `outputs()` | before the first timestep, then at the end of every timestep |

Within a phase, connections deliver in the order they were made, and each reads
`outputs()` just before its delivery. A module that computes its answer in
`receive_inputs()` can therefore answer within the same exchange: connect SGF to
a turbine module first and the turbine module to SGF second, and the forces have
the time of the velocities they come from. `end_of_step` also works with one
nonlinear iteration. It delivers before `finalize_time_step()`, so that
checkpoints include the data.

## Coupled SGF actuators

An SGF actuator of type `CoupledLine` sends the fluid velocity at its points and
applies the forces it receives; the SGF documentation of its inputs describes the
messages. Each needs a module that gives the positions of its points with the
initialization data: SGF waits for them, and preparation stops with an error if
none arrive. Use `end_of_step` connections for the velocities and forces. To
iterate within the timestep, add `timestep` connections in both directions and use
several nonlinear iterations: SGF then repeats the step with the mean of the
forces at both ends of it, in place of the forces it predicted.

The `Prescribed` module can supply such an actuator with positions and forces from
a schedule. Use `target_sgf` with the label of the actuator:

```yaml
target_sgf: T1
positions:
  - [6., 7., 8.]
  - [6., 9., 8.]
velocity: [0., 2., 0.]
loads:
  - point: 0
    start_step: 1
    force: [4., 0., 1.]
```

`positions` has one entry per actuator point, at time zero, and the optional
`velocity` moves all of them. `force` is the force of the fluid on the actuator in
newtons, in the global frame; SGF applies the opposite force to the fluid. Start
steps and replacement work as for FMB loads below. SGF extrapolates forces in time
by default, also across a jump in the schedule; set
`Actuator.load_accuracy = first` in the SGF input to apply them as they are.
`prescribed_inp` may list several files, each for a different actuator or FMB
instance. The module runs on the ranks of its target. It sends its forces at the
end of every timestep only, so nonlinear iterations do not change them.

Instead of `positions`, `velocity` and `loads`, a `series` file can give the
state at the time of every step:

```yaml
target_sgf: T0
series: T0-series.json
```

The file (JSON or YAML) has `times`, and `positions` and `forces` with one
entry per time, each with one vector per actuator point. The times have to
include the start time and the end of every step. The force of an entry is the
one at its time, and the positions are sent one step ahead, so that SGF has
them at both ends of its next step. `test/replay` uses this to repeat a
standalone SGF turbine run with the driver.

With `output: <file>`, the module writes the fluid state that the actuator
samples at its points to a CSV file, at the start and after every step: `time`,
`point`, the position, the velocity and the density. The regression tests
compare these files with the reference results in `test/reference`.

## Prescribed FMB loads

The driver-owned `Prescribed` module supplies six-component nodal forces
`[Fx, Fy, Fz, Mx, My, Mz]`. It uses the same adapter as FMB, but its preparation
reports no progress until `PrescribedSource` receives initialization JSON.
Select it with `prescribed_inp` (a filename or list)
alongside `kynema_fmb_inp`. Each prescribed YAML file names one FMB instance:

```yaml
target_fmb: 1
loads:
  - node: 0
    start_step: 22
    force: [0., 0., 50., 0., 0., 0.]
```

FMB instance IDs and start steps are one-based; node indices are zero-based.
Forces default to zero. Each entry replaces that node's force starting at the
specified step until the next entry for that node. Duplicate node/start-step
pairs are errors. Only one prescribed module may target each FMB instance.
It runs on its target's communicator, so `--fmb` and `fmb_procs` also determine
its ranks; there is no separate rank allocation or MPI transfer.
During preparation, the target sends initialization JSON describing its time
and step, timestep size, output field name and version, and the number of items
and components. Prescribed uses only that JSON and its YAML schedule; it does not
include FMB headers or query the FMB object. During timestepping the connection
runs in the other direction, from Prescribed to FMB.

Use at least two nonlinear iterations: FMB predicts loads on the first
iteration. After a module calculates its outputs, the driver routes its JSON
`outputs()` to the connected module's `receive_inputs()` for the next iteration.
The prescribed module publishes version 1 with a `nodal_forces` field containing
one six-component load per node in node order. FMB's JSON output contains
`version` and `nodal_poses`, one `[x, y, z, qw, qx, qy, qz]` row per node.
Nothing currently consumes FMB's JSON output. CFD overset exchange is unchanged.

FMB's `simulation.output_file` enables CSV output of every node's position and
quaternion, with the completed step and time, once per finalized timestep on
the instance's rank zero. The driver selects that rank and passes FMB a
plain output flag. Give separate output paths to separate FMB instances.

The `fmb-6dof-modular` regressions launch `kynema_driver` using these YAML inputs
and compare all output rows with `test/reference/fmb-6dof-modular/fmb-response.csv` at absolute tolerance `1e-10`.
The saved reference was generated from the original standalone FMB sequence
(predict/advance, apply loads/reset/advance, output/finalize), for 40 steps of
0.125 seconds, applying 50 N vertically to the mass starting at step 22.
The Picard variant uses three nonlinear iterations and one extra correction.
