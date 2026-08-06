# Process-Pinned MJX CPU Workers

`Scripts/benchmark_mjx_cpu_workers.py` measures independent MJX-JAX rollouts
with explicit CPU placement. It complements the vectorized
`benchmark_mjx_cpu.py`; it does not replace that batch benchmark.

The launcher uses the multiprocessing `spawn` context. Every child applies its
CPU affinity before importing JAX, loads and compiles its own MJX runtime,
performs its warmup, and waits at a shared start gate. This avoids unsafe JAX
forking and prevents XLA worker pools from migrating across physical cores.

By default, the launcher selects one logical CPU from each physical core and
starts four workers. `--workers` controls process-level parallelism, while
`--batch-per-worker` adds an MJX vectorized batch inside every process. An
explicit `--cpu-list` overrides automatic physical-core selection.

Throughput uses the slowest synchronized worker interval. Coordinator wall
time and per-worker minimum, median, and maximum times are reported separately,
so queue and process teardown overhead cannot be mistaken for physics work.

## Usage

```bash
cd /sata/axin/UE_projects/MyProject3/Plugins/UnrealRoboticsLab

# Four independent environments on four physical cores.
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mjx_cpu_workers.py \
  --workers 4

# One worker per physical core on the current 20-core host.
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mjx_cpu_workers.py \
  --workers 20

# Explicit placement with a small local batch in each process.
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mjx_cpu_workers.py \
  --cpu-list 0,2,4,6 \
  --batch-per-worker 8 \
  --precision float32
```

Each process owns a separate XLA runtime and compilation cache. Increasing
worker count therefore raises startup time and memory consumption even though
compilation is excluded from measured throughput. Keep the model, precision,
state, controls, warmup, and timed step count aligned when comparing this path
with native MuJoCo workers.
