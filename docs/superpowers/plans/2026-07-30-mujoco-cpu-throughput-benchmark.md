# MuJoCo CPU Throughput Benchmark Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Benchmark URLab's bundled CPU MuJoCo 3.10.0 independently using the same Unitree G1 flat model and replay state as the earlier MuJoCo Warp benchmark.

**Architecture:** A Python launcher loads and expands the NPZ replay, writes a temporary binary trajectory, builds a small C++ executable when needed, and runs single-thread and aggregate all-core profiles. The C++ executable links directly to `third_party/install/MuJoCo/lib/libmujoco.so`, owns one `mjData` per worker, and times only repeated `mj_step` calls.

**Tech Stack:** Python 3, NumPy, C++17, pthreads, MuJoCo 3.10.0 C API, pytest.

---

### Task 1: Replay Preparation

**Files:**
- Create: `Scripts/benchmarks/test_benchmark_mujoco_cpu.py`
- Create: `Scripts/benchmark_mujoco_cpu.py`

- [ ] Add tests proving replay controls are held for the ratio between replay and model timesteps.
- [ ] Run the focused pytest file and observe the missing-module failure.
- [ ] Implement replay loading, validation, step limiting, and the binary interchange format.
- [ ] Run the focused pytest file and confirm the replay tests pass.

### Task 2: Exact Bundled-Library Benchmark

**Files:**
- Create: `Scripts/benchmarks/mujoco_cpu_benchmark.cpp`
- Modify: `Scripts/benchmark_mujoco_cpu.py`

- [ ] Add tests for the compiler command and default bundled include/library paths.
- [ ] Run the focused pytest file and observe the expected failure.
- [ ] Implement stale-build detection and compilation with an absolute runtime search path to the bundled MuJoCo library.
- [ ] Implement C++ model loading, replay initialization, warmup, parallel rollout timing, and throughput/statistics output.
- [ ] Run the focused pytest file and confirm all launcher tests pass.

### Task 3: End-to-End Verification and Documentation

**Files:**
- Create: `docs/development/2026-07-30-standalone-mujoco-cpu-benchmark.md`

- [ ] Run a short one-worker benchmark against `unitree_g1/scene_flat.xml`.
- [ ] Confirm the executable reports MuJoCo 3.10.0, simulation steps/s, realtime factor, contacts, constraints, and solver iterations.
- [ ] Run the default launcher help and verify its paths and comparison modes are clear.
- [ ] Record the benchmark's ownership, comparison semantics, and maintenance constraints in the development log.
