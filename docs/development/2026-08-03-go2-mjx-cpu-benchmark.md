# Go2 MJX CPU Benchmark

`Scripts/benchmark_mjx_cpu.py` measures MJX-JAX physics throughput on the CPU
without Unreal Engine or URLab. The launcher forces the JAX CPU backend,
supports float64 and float32 execution, and reports compilation separately from
the synchronized simulation interval.

The default model is the explicit DeepMind MJX scene:

```text
/sata/assets/menagerie/mjcf/unitree_go2_deepmind/scene_mjx.xml
```

The RL Gym `flat.xml` remains the default for the standalone native Go2
benchmark, but MJX 3.10 cannot convert it because cylinder-box collisions are
unsupported. The MJX launcher never rewrites or silently substitutes a model;
an incompatible `--model` exits with the original conversion error.

## Workload Contract

Each environment starts from model `qpos0`, zero velocity, and zero controls.
The default run performs 1,000 untimed warmup steps and 20,000 timed steps.
Model loading, MJX conversion, XLA compilation, warmup, and device
synchronization setup are outside the measured interval. The timer ends only
after `jax.block_until_ready`, so asynchronous JAX execution cannot inflate
throughput.

Batch size 1 measures sequential single-scene latency. Larger values use the
same vmapped step function and report both trajectory steps per second and
aggregate environment steps per second. Keep those metrics separate when
comparing real-time control with batched training workloads.

For a backend comparison, run native MuJoCo against the same MJX scene rather
than its normal `flat.xml` default:

```bash
/home/xin/app/miniconda3/envs/urlab/bin/python \
  Scripts/benchmark_mujoco_cpu.py \
  --profile go2-raw \
  --mode single \
  --model /sata/assets/menagerie/mjcf/unitree_go2_deepmind/scene_mjx.xml
```

The `urlab` conda environment owns the optional `mujoco-mjx==3.10.0`
dependency. Keep its version aligned with the MuJoCo Python package when
updating either benchmark.
