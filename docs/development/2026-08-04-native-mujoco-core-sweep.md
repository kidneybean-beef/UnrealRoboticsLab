# Native MuJoCo CPU Core Sweep

## Purpose

Added a native MuJoCo scaling benchmark for direct comparison with the MJX CPU
worker benchmark. It uses URLab's bundled MuJoCo 3.10.0 and the DeepMind Go2
`scene_mjx.xml` model, with one independent simulation world per worker.

The native Go2 profile defaults match the MJX worker benchmark: 20,000 timed
steps, 1,000 untimed warmup steps, and the same `scene_mjx.xml` model.

## Design

- `Scripts/benchmark_mujoco_cpu.py` can discover one allowed logical CPU per
  physical core for a manually selected worker count.
- Every worker receives its own `mjData`, starts from `qpos0` with zero velocity
  and zero control, and is pinned to a distinct physical core.
- Model loading, data allocation, and warmup are excluded from timed execution.
- The C++ runner accepts an optional CPU list. Existing unpinned invocations are
  unchanged.
- Output distinguishes per-trajectory throughput from aggregate throughput over
  all concurrent worlds.

## Usage

```bash
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mujoco_cpu.py \
  --profile go2-raw \
  --mode aggregate \
  --workers 8 \
  --pin-physical-cores
```

Repeat the command with different `--workers` values for a manual core-count
sweep. Use `--cpu-list` instead of `--pin-physical-cores` to select exact logical
CPU IDs; its length must equal the active worker count.
