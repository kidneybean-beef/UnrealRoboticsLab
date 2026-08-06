#!/usr/bin/env python3
"""Benchmark a Go2 MJCF with MJX-JAX on CPU."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import sys
import time
from typing import NamedTuple

import numpy as np


DEFAULT_MODEL = Path(
    "/sata/assets/menagerie/mjcf/unitree_go2_deepmind/scene_mjx.xml"
)


class BenchmarkMetrics(NamedTuple):
    trajectory_steps_per_s: float
    aggregate_steps_per_s: float
    time_per_batch_step_us: float
    realtime_factor_per_world: float


def parse_batch_sizes(value: str) -> tuple[int, ...]:
    """Parse a comma-separated, ordered set of positive batch sizes."""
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


def _load_runtime(precision: str):
    # This assignment precedes JAX import so a machine with a GPU cannot
    # silently turn this into an accelerator benchmark.
    os.environ["JAX_PLATFORMS"] = "cpu"
    try:
        import jax
        import jax.numpy as jnp
        import mujoco
        from mujoco import mjx
    except ImportError as exc:
        raise RuntimeError(
            "MJX is not installed; in the urlab environment run "
            "`python -m pip install mujoco-mjx==3.10.0`"
        ) from exc

    jax.config.update("jax_enable_x64", precision == "float64")
    backend = jax.default_backend()
    if backend != "cpu":
        raise RuntimeError(f"expected JAX CPU backend, got {backend!r}")
    return jax, jnp, mujoco, mjx


def _make_batched_data(jax, jnp, mjx, mjx_model, batch_size: int):
    data = mjx.make_data(mjx_model)
    data = data.replace(
        qvel=jnp.zeros_like(data.qvel),
        ctrl=jnp.zeros_like(data.ctrl),
    )
    return jax.tree.map(
        lambda value: jnp.broadcast_to(value, (batch_size,) + value.shape),
        data,
    )


def _make_scan_runner(jax, mjx, mjx_model, steps: int):
    batched_step = jax.vmap(mjx.step, in_axes=(None, 0))

    def run(data):
        def scan_step(carry, _):
            return batched_step(mjx_model, carry), None

        return jax.lax.scan(scan_step, data, xs=None, length=steps)[0]

    return jax.jit(run)


def _compile_runner(jax, runner, data):
    start = time.perf_counter()
    compiled = runner.lower(data).compile()
    compile_s = time.perf_counter() - start
    return compiled, compile_s


def _run_batch(
    *,
    jax,
    jnp,
    mjx,
    mjx_model,
    batch_size: int,
    warmup_steps: int,
    timed_steps: int,
    timestep: float,
) -> bool:
    data = _make_batched_data(jax, jnp, mjx, mjx_model, batch_size)

    warmup_compile_s = 0.0
    if warmup_steps:
        warmup = _make_scan_runner(jax, mjx, mjx_model, warmup_steps)
        compiled_warmup, warmup_compile_s = _compile_runner(jax, warmup, data)
        data = jax.block_until_ready(compiled_warmup(data))

    runner = _make_scan_runner(jax, mjx, mjx_model, timed_steps)
    compiled, timed_compile_s = _compile_runner(jax, runner, data)

    start = time.perf_counter()
    data = compiled(data)
    data = jax.block_until_ready(data)
    wall_s = time.perf_counter() - start

    metrics = calculate_metrics(
        steps=timed_steps,
        batch_size=batch_size,
        timestep=timestep,
        wall_s=wall_s,
    )
    qpos = np.asarray(data.qpos)
    finite = bool(np.isfinite(qpos).all())
    active_contacts = np.asarray(data._impl.contact.dist) <= 0.0

    print(f"\n=== MJX-JAX CPU batch={batch_size} ===")
    print(f"warmup_compile_s: {warmup_compile_s:.6f}")
    print(f"timed_compile_s: {timed_compile_s:.6f}")
    print(f"run_time_s: {wall_s:.6f}")
    print(f"steps_per_world: {timed_steps}")
    print(f"total_steps: {batch_size * timed_steps}")
    print(f"trajectory_steps_per_second: {metrics.trajectory_steps_per_s:.3f}")
    print(f"aggregate_steps_per_second: {metrics.aggregate_steps_per_s:.3f}")
    print(f"time_per_batch_step_us: {metrics.time_per_batch_step_us:.3f}")
    print(f"realtime_factor_per_world: {metrics.realtime_factor_per_world:.3f}")
    print(
        "final_active_contacts_mean: "
        f"{float(active_contacts.sum(axis=-1).mean()):.3f}"
    )
    print(f"final_qpos_checksum: {float(qpos.sum()):.9f}")
    print(f"finite_worlds: {batch_size if finite else 0}/{batch_size}")
    return finite


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Benchmark an MJX-compatible Go2 MJCF on the JAX CPU backend. "
            "Compilation and warmup are excluded from throughput timing."
        )
    )
    parser.add_argument(
        "--model",
        type=Path,
        default=DEFAULT_MODEL,
        help=(
            "MJX-compatible scene (default: DeepMind unitree_go2 "
            "scene_mjx.xml)"
        ),
    )
    parser.add_argument(
        "--batch-sizes",
        default="1",
        help="comma-separated environment batch sizes (default: 1)",
    )
    parser.add_argument("--steps", type=int, default=20_000)
    parser.add_argument("--warmup-steps", type=int, default=1_000)
    parser.add_argument(
        "--precision",
        choices=("float64", "float32"),
        default="float64",
        help="JAX physics precision (default: float64 for native comparison)",
    )
    return parser.parse_args()


def main() -> int:
    args = _parse_args()
    if args.steps <= 0:
        raise ValueError("--steps must be positive")
    if args.warmup_steps < 0:
        raise ValueError("--warmup-steps must be nonnegative")
    batch_sizes = parse_batch_sizes(args.batch_sizes)
    model_path = _require_model(args.model)
    jax, jnp, mujoco, mjx = _load_runtime(args.precision)

    load_start = time.perf_counter()
    model = mujoco.MjModel.from_xml_path(str(model_path))
    try:
        mjx_model = mjx.put_model(model)
    except NotImplementedError as exc:
        raise RuntimeError(
            f"model is not compatible with MJX-JAX: {model_path}: {exc}. "
            "No alternate model was substituted."
        ) from exc
    model_conversion_s = time.perf_counter() - load_start

    print(
        "Benchmark input: "
        f"backend={jax.default_backend()} implementation=mjx-jax "
        f"precision={args.precision} model={model_path}"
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
    print(f"model_load_and_conversion_s: {model_conversion_s:.6f}")
    print("Timed work excludes model loading, MJX conversion, compilation, and warmup.")
    print(
        "Native comparison model: "
        f"Scripts/benchmark_mujoco_cpu.py --profile go2-raw --model {model_path}"
    )

    all_finite = True
    for batch_size in batch_sizes:
        all_finite = _run_batch(
            jax=jax,
            jnp=jnp,
            mjx=mjx,
            mjx_model=mjx_model,
            batch_size=batch_size,
            warmup_steps=args.warmup_steps,
            timed_steps=args.steps,
            timestep=float(model.opt.timestep),
        ) and all_finite
    return 0 if all_finite else 3


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (FileNotFoundError, RuntimeError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
