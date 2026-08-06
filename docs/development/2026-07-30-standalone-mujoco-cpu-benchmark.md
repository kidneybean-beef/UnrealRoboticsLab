# Standalone MuJoCo CPU Throughput Benchmark

## Purpose

`Scripts/benchmark_mujoco_cpu.py` measures CPU physics throughput without
starting Unreal Engine or URLab. It links a small C++ runner directly to the
MuJoCo 3.10.0 headers and shared library installed under
`third_party/install/MuJoCo`, so it exercises the same MuJoCo build as the
plugin.

The default `go2-raw` profile loads:

- `/sata/assets/menagerie/mjcf/unitree_go2_rl_gym/flat.xml`
- its included `go2.xml` model and local mesh assets
- model-default `qpos`, zero `qvel`, and twelve zero motor torques

It performs 1,000 untimed warmup steps followed by 20,000 timed steps. Control
noise is disabled. This profile intentionally has no PD, stand-up, or policy
controller; the robot falls and settles under raw zero torque.

The optional `g1-replay` profile reproduces the earlier MuJoCo Warp
`unitree_g1_flat` environment:

- `benchmarks/unitree_g1/scene_flat.xml`
- `benchmarks/unitree_g1/unitree_g1_mjlab.xml`
- `benchmarks/unitree_g1/shuffle_dance.npz`
- Unitree G1 meshes from the local MuJoCo Menagerie checkout

For G1, the launcher stages the XML files and a mesh-directory symlink under
`Intermediate/Benchmarks`. Source benchmark and asset repositories remain
unchanged.

## Timing Model

The Python layer prepares the selected initial state and control trajectory.
For G1 it validates the replay against the model and repeats each replay control
according to the ratio between replay and physics timesteps. The C++ runner
restores `qpos` and `qvel`, performs the configured untimed warmup, and times
only control assignment and `mj_step` calls.

Two profiles are available:

- `single` uses one `mjData` and one worker thread for per-core throughput.
- `aggregate` uses one independent `mjData` per worker and reports total CPU
  throughput across all workers.
- `both`, the default, runs the profiles sequentially.

MuJoCo Warp batches 8,192 worlds on the GPU. The CPU aggregate profile instead
uses the requested CPU worker count, defaulting to the machine's logical CPU
count. Therefore compare total steps per second while keeping the model,
initial state, controls, timestep, and noise configuration aligned; worker and
world counts describe different hardware execution strategies.

## Usage

Run through the URLab conda environment because the launcher uses NumPy and
MuJoCo's Python model loader during preparation:

```bash
cd /sata/axin/UE_projects/MyProject3/Plugins/UnrealRoboticsLab

/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mujoco_cpu.py
```

Useful focused runs:

```bash
# Default Go2 raw-control per-core comparison.
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mujoco_cpu.py --profile go2-raw --mode single

# Earlier MuJoCo Warp G1 replay workload.
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mujoco_cpu.py --profile g1-replay --mode single

# Aggregate throughput with a fixed worker count.
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mujoco_cpu.py --mode aggregate --workers 14

# Short build and integration check.
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mujoco_cpu.py --mode single --steps 100
```

The C++ executable is rebuilt when its source or the bundled MuJoCo library is
newer. Use `--rebuild` to force recompilation.

## Maintenance

Keep model loading and allocation outside the timed region. Changes to replay
interpolation, initialization, control noise, or warmup semantics affect
comparability with MuJoCo Warp and should be made explicitly in both the
implementation and this note.

For a URLab integration comparison, use Direct mode with controller bypass
(`control_mode="raw"`), the same `flat.xml`, model-default state, zero controls,
1,000 warmup steps, and 20,000 measured steps. The earlier URLab Go2 result used
an active standing controller and is not directly comparable to `go2-raw`.
