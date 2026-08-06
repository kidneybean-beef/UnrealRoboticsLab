#!/usr/bin/env python3
"""Benchmark a Go2 MJCF with MuJoCo Warp on an NVIDIA GPU."""

from __future__ import annotations

import argparse
from pathlib import Path
import sys
import time
from typing import NamedTuple

import numpy as np


DEFAULT_MODEL = Path(
    "/sata/assets/menagerie/mjcf/unitree_go2_deepmind/scene_mjx.xml"
)
DEFAULT_STEPS = 20_000
DEFAULT_WARMUP_STEPS = 1_000


class BenchmarkMetrics(NamedTuple):
    trajectory_steps_per_s: float
    aggregate_steps_per_s: float
    time_per_batch_step_us: float
    realtime_factor_per_world: float


def parse_batch_sizes(value: str) -> tuple[int, ...]:
    parts = value.split(",")
    if not value or any(not part.strip() for part in parts):
        raise ValueError("batch sizes must be comma-separated positive integers")
    result: list[int] = []
    try:
        for part in parts:
            size = int(part.strip())
            if size <= 0:
                raise ValueError
            if size not in result:
                result.append(size)
    except ValueError as exc:
        raise ValueError(
            "batch sizes must be comma-separated positive integers"
        ) from exc
    return tuple(result)


def calculate_metrics(
    *,
    steps: int,
    batch_size: int,
    timestep: float,
    wall_s: float,
) -> BenchmarkMetrics:
    if steps <= 0 or batch_size <= 0 or timestep <= 0.0 or wall_s <= 0.0:
        raise ValueError("benchmark metric inputs must be positive")
    trajectory_steps_per_s = steps / wall_s
    return BenchmarkMetrics(
        trajectory_steps_per_s=trajectory_steps_per_s,
        aggregate_steps_per_s=batch_size * trajectory_steps_per_s,
        time_per_batch_step_us=1.0e6 * wall_s / steps,
        realtime_factor_per_world=steps * timestep / wall_s,
    )


def _require_model(path: Path) -> Path:
    resolved = path.expanduser().resolve()
    if not resolved.is_file():
        raise FileNotFoundError(f"MJCF model not found: {resolved}")
    return resolved


def _load_runtime():
    try:
        import mujoco
        import mujoco_warp as mjw
        import warp as wp
    except ImportError as exc:
        raise RuntimeError(
            "MuJoCo Warp is not installed in this environment; install the local "
            "/sata/axin/mujoco_warp checkout first"
        ) from exc
    return mujoco, mjw, wp


def _launch_steps(wp, graph, steps: int) -> None:
    for _ in range(steps):
        wp.capture_launch(graph)
        wp.synchronize()


def _run_batch(
    *,
    mujoco,
    mjw,
    wp,
    native_model,
    batch_size: int,
    warmup_steps: int,
    timed_steps: int,
    device: str,
) -> bool:
    native_data = mujoco.MjData(native_model)
    native_data.qvel[:] = 0.0
    native_data.ctrl[:] = 0.0

    with wp.ScopedDevice(wp.get_device(device)):
        conversion_start = time.perf_counter()
        model = mjw.put_model(native_model)
        data = mjw.put_data(native_model, native_data, nworld=batch_size)
        conversion_s = time.perf_counter() - conversion_start

        capture_start = time.perf_counter()
        with wp.ScopedCapture() as capture:
            mjw.step(model, data)
        capture_s = time.perf_counter() - capture_start

        _launch_steps(wp, capture.graph, warmup_steps)

        start = time.perf_counter()
        _launch_steps(wp, capture.graph, timed_steps)
        wall_s = time.perf_counter() - start

        qpos = data.qpos.numpy()
        overflow = data.overflow.numpy()

    finite_worlds = int(np.isfinite(qpos).all(axis=1).sum())
    overflow_worlds = int(np.count_nonzero(overflow))
    metrics = calculate_metrics(
        steps=timed_steps,
        batch_size=batch_size,
        timestep=float(native_model.opt.timestep),
        wall_s=wall_s,
    )

    print(f"\n=== MuJoCo Warp CUDA batch={batch_size} ===")
    print(f"model_and_data_conversion_s: {conversion_s:.6f}")
    print(f"graph_capture_and_jit_s: {capture_s:.6f}")
    print(f"run_time_s: {wall_s:.6f}")
    print(f"steps_per_world: {timed_steps}")
    print(f"total_steps: {batch_size * timed_steps}")
    print(f"trajectory_steps_per_second: {metrics.trajectory_steps_per_s:.3f}")
    print(f"aggregate_steps_per_second: {metrics.aggregate_steps_per_s:.3f}")
    print(f"time_per_batch_step_us: {metrics.time_per_batch_step_us:.3f}")
    print(f"realtime_factor_per_world: {metrics.realtime_factor_per_world:.3f}")
    print(f"final_qpos_checksum: {float(qpos.sum()):.9f}")
    print(f"finite_worlds: {finite_worlds}/{batch_size}")
    print(f"overflow_worlds: {overflow_worlds}/{batch_size}")
    return finite_worlds == batch_size and overflow_worlds == 0


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Benchmark an MJCF with MuJoCo Warp on CUDA. Model conversion, graph "
            "capture/JIT, and warmup are excluded from throughput timing."
        )
    )
    parser.add_argument("--model", type=Path, default=DEFAULT_MODEL)
    parser.add_argument(
        "--batch-sizes",
        default="1",
        help="comma-separated world batch sizes (default: 1)",
    )
    parser.add_argument("--steps", type=int, default=DEFAULT_STEPS)
    parser.add_argument(
        "--warmup-steps",
        type=int,
        default=DEFAULT_WARMUP_STEPS,
    )
    parser.add_argument("--device", default="cuda:0")
    return parser.parse_args()


def main() -> int:
    args = _parse_args()
    if args.steps <= 0:
        raise ValueError("--steps must be positive")
    if args.warmup_steps < 0:
        raise ValueError("--warmup-steps must be nonnegative")

    batch_sizes = parse_batch_sizes(args.batch_sizes)
    model_path = _require_model(args.model)
    mujoco, mjw, wp = _load_runtime()
    wp.config.log_level = wp.LOG_WARNING
    wp.init()
    device = wp.get_device(args.device)
    if not device.is_cuda:
        raise RuntimeError(f"MuJoCo Warp benchmark requires CUDA, got {device}")

    model = mujoco.MjModel.from_xml_path(str(model_path))
    print(
        "Benchmark input: "
        f"implementation=mujoco-warp device={device} precision=float32 "
        f"model={model_path}"
    )
    print(
        f"model: nq={model.nq} nv={model.nv} nu={model.nu} "
        f"nbody={model.nbody} ngeom={model.ngeom} dt={model.opt.timestep:g}s"
    )
    print(
        f"workload: qpos=qpos0 qvel=zeros ctrl=zeros "
        f"warmup_steps={args.warmup_steps} timed_steps={args.steps} "
        f"batch_sizes={list(batch_sizes)}"
    )
    print("Timed work excludes model/data conversion, graph capture/JIT, and warmup.")

    all_valid = True
    for batch_size in batch_sizes:
        all_valid = _run_batch(
            mujoco=mujoco,
            mjw=mjw,
            wp=wp,
            native_model=model,
            batch_size=batch_size,
            warmup_steps=args.warmup_steps,
            timed_steps=args.steps,
            device=args.device,
        ) and all_valid
    return 0 if all_valid else 3


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (FileNotFoundError, RuntimeError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
