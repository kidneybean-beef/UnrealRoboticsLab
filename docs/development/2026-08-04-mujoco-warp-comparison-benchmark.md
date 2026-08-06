# MuJoCo Warp Comparison Benchmark

## Purpose

Added `Scripts/benchmark_mujoco_warp.py` for direct throughput comparisons with
the native MuJoCo and MJX CPU launchers. The earlier MuJoCo Warp measurement
used upstream `mjwarp-testspeed` with the G1 replay workload. That tool remains
unchanged under `/sata/axin/mujoco_warp`.

## Comparison Contract

The new launcher defaults to the DeepMind Go2 `scene_mjx.xml`, model-default
positions, zero velocity, zero control, 1,000 untimed warmup steps, and 20,000
timed steps. MuJoCo Warp performs its physics in float32 on CUDA. Model/data
conversion, graph capture/JIT, and warmup are excluded from timing.

The timed loop launches the captured one-step Warp graph and synchronizes each
step, matching the timing structure of upstream `mjwarp-testspeed`. Output uses
the same trajectory and aggregate throughput terminology as the MJX benchmark.

## Usage

```bash
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mujoco_warp.py \
  --batch-sizes 1,8,32
```

Each batch size is initialized and measured independently. Increase batch size
to measure GPU throughput scaling; it is the number of concurrent worlds.
