#!/usr/bin/env python3
"""Benchmark MJX CPU throughput with process-pinned rollout workers."""

from __future__ import annotations

import argparse
import multiprocessing as mp
import os
from pathlib import Path
import queue
import statistics
import sys
import time
import traceback
from typing import NamedTuple


SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import benchmark_mjx_cpu as single_process  # noqa: E402


DEFAULT_MODEL = single_process.DEFAULT_MODEL


class ParallelMetrics(NamedTuple):
    trajectory_steps_per_s: float
    aggregate_steps_per_s: float
    time_per_global_step_us: float
    realtime_factor_per_world: float


def parse_cpu_list(value: str) -> tuple[int, ...]:
    parts = value.split(",")
    if not value or any(not part.strip() for part in parts):
        raise ValueError("CPU list must contain comma-separated nonnegative integers")
    try:
        cpus = tuple(int(part.strip()) for part in parts)
    except ValueError as exc:
        raise ValueError(
            "CPU list must contain comma-separated nonnegative integers"
        ) from exc
    if any(cpu < 0 for cpu in cpus) or len(set(cpus)) != len(cpus):
        raise ValueError("CPU list must contain distinct nonnegative CPU IDs")
    return cpus


def select_physical_cpus(
    topology: list[tuple[int, int, int]],
    *,
    affinity: set[int],
) -> tuple[int, ...]:
    """Select the first allowed logical CPU for every physical core."""
    selected: list[int] = []
    seen_cores: set[tuple[int, int]] = set()
    for cpu, package, core in sorted(topology):
        physical_core = (package, core)
        if cpu in affinity and physical_core not in seen_cores:
            selected.append(cpu)
            seen_cores.add(physical_core)
    return tuple(selected)


def assign_worker_cpus(cpus: tuple[int, ...], workers: int) -> tuple[int, ...]:
    if workers <= 0:
        raise ValueError("--workers must be positive")
    if workers > len(cpus):
        raise ValueError(
            f"requested {workers} workers but only {len(cpus)} CPU cores are selected"
        )
    return cpus[:workers]


def calculate_parallel_metrics(
    *,
    steps: int,
    workers: int,
    batch_per_worker: int,
    timestep: float,
    wall_s: float,
) -> ParallelMetrics:
    if (
        steps <= 0
        or workers <= 0
        or batch_per_worker <= 0
        or timestep <= 0.0
        or wall_s <= 0.0
    ):
        raise ValueError("parallel benchmark metric inputs must be positive")
    trajectory_steps_per_s = steps / wall_s
    return ParallelMetrics(
        trajectory_steps_per_s=trajectory_steps_per_s,
        aggregate_steps_per_s=(
            workers * batch_per_worker * trajectory_steps_per_s
        ),
        time_per_global_step_us=1.0e6 * wall_s / steps,
        realtime_factor_per_world=steps * timestep / wall_s,
    )


def _read_cpu_topology(affinity: set[int]) -> list[tuple[int, int, int]]:
    topology: list[tuple[int, int, int]] = []
    root = Path("/sys/devices/system/cpu")
    for cpu in sorted(affinity):
        cpu_root = root / f"cpu{cpu}" / "topology"
        try:
            package = int((cpu_root / "physical_package_id").read_text().strip())
            core = int((cpu_root / "core_id").read_text().strip())
        except (FileNotFoundError, ValueError):
            package, core = 0, cpu
        topology.append((cpu, package, core))
    return topology


def _worker_main(
    worker_id: int,
    cpu: int,
    model_path: str,
    precision: str,
    batch_per_worker: int,
    warmup_steps: int,
    timed_steps: int,
    start_event,
    ready_queue,
    result_queue,
) -> None:
    try:
        os.sched_setaffinity(0, {cpu})
        os.environ["OMP_NUM_THREADS"] = "1"
        os.environ["MKL_NUM_THREADS"] = "1"
        os.environ["OPENBLAS_NUM_THREADS"] = "1"

        jax, jnp, mujoco, mjx = single_process._load_runtime(precision)
        model = mujoco.MjModel.from_xml_path(model_path)
        try:
            mjx_model = mjx.put_model(model)
        except NotImplementedError as exc:
            raise RuntimeError(f"model is not compatible with MJX-JAX: {exc}") from exc

        data = single_process._make_batched_data(
            jax,
            jnp,
            mjx,
            mjx_model,
            batch_per_worker,
        )
        warmup_compile_s = 0.0
        if warmup_steps:
            warmup = single_process._make_scan_runner(
                jax,
                mjx,
                mjx_model,
                warmup_steps,
            )
            compiled_warmup, warmup_compile_s = single_process._compile_runner(
                jax,
                warmup,
                data,
            )
            data = jax.block_until_ready(compiled_warmup(data))

        runner = single_process._make_scan_runner(
            jax,
            mjx,
            mjx_model,
            timed_steps,
        )
        compiled, timed_compile_s = single_process._compile_runner(jax, runner, data)
        ready_queue.put(
            {
                "status": "ready",
                "worker": worker_id,
                "cpu": cpu,
                "warmup_compile_s": warmup_compile_s,
                "timed_compile_s": timed_compile_s,
                "timestep": float(model.opt.timestep),
            }
        )

        start_event.wait()
        start = time.perf_counter()
        data = jax.block_until_ready(compiled(data))
        wall_s = time.perf_counter() - start
        finite_worlds = int(
            jnp.isfinite(data.qpos).all(axis=-1).sum().item()
        )
        result_queue.put(
            {
                "status": "ok",
                "worker": worker_id,
                "cpu": cpu,
                "wall_s": wall_s,
                "finite_worlds": finite_worlds,
            }
        )
    except BaseException:
        message = {
            "status": "error",
            "worker": worker_id,
            "cpu": cpu,
            "traceback": traceback.format_exc(),
        }
        target = result_queue if start_event.is_set() else ready_queue
        target.put(message)


def _receive_messages(message_queue, count: int, timeout_s: float) -> list[dict]:
    deadline = time.monotonic() + timeout_s
    messages: list[dict] = []
    while len(messages) < count:
        remaining = deadline - time.monotonic()
        if remaining <= 0.0:
            raise TimeoutError(f"timed out after receiving {len(messages)}/{count} workers")
        try:
            messages.append(message_queue.get(timeout=remaining))
        except queue.Empty as exc:
            raise TimeoutError(
                f"timed out after receiving {len(messages)}/{count} workers"
            ) from exc
    return messages


def _stop_processes(processes: list[mp.Process]) -> None:
    for process in processes:
        if process.is_alive():
            process.terminate()
    for process in processes:
        process.join(timeout=5.0)


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Benchmark independent MJX CPU rollout workers pinned to distinct "
            "physical cores. Compilation and warmup are excluded from timing."
        )
    )
    parser.add_argument("--model", type=Path, default=DEFAULT_MODEL)
    parser.add_argument(
        "--workers",
        type=int,
        help="worker processes (default: 4, or every explicit --cpu-list entry)",
    )
    parser.add_argument(
        "--cpu-list",
        help="explicit logical CPU IDs, for example 0,2,4,6",
    )
    parser.add_argument("--batch-per-worker", type=int, default=1)
    parser.add_argument("--steps", type=int, default=20_000)
    parser.add_argument("--warmup-steps", type=int, default=1_000)
    parser.add_argument(
        "--precision",
        choices=("float64", "float32"),
        default="float64",
    )
    parser.add_argument("--startup-timeout", type=float, default=600.0)
    parser.add_argument("--run-timeout", type=float, default=3600.0)
    return parser.parse_args()


def main() -> int:
    args = _parse_args()
    model_path = args.model.expanduser().resolve()
    if not model_path.is_file():
        raise FileNotFoundError(f"MJCF model not found: {model_path}")
    if args.steps <= 0 or args.batch_per_worker <= 0:
        raise ValueError("--steps and --batch-per-worker must be positive")
    if args.warmup_steps < 0:
        raise ValueError("--warmup-steps must be nonnegative")
    if args.startup_timeout <= 0.0 or args.run_timeout <= 0.0:
        raise ValueError("worker timeouts must be positive")

    affinity = set(os.sched_getaffinity(0))
    if args.cpu_list:
        available_cpus = parse_cpu_list(args.cpu_list)
        unavailable = sorted(set(available_cpus) - affinity)
        if unavailable:
            raise ValueError(f"CPU list contains unavailable CPUs: {unavailable}")
    else:
        available_cpus = select_physical_cpus(
            _read_cpu_topology(affinity),
            affinity=affinity,
        )
    worker_count = args.workers
    if worker_count is None:
        worker_count = len(available_cpus) if args.cpu_list else min(4, len(available_cpus))
    worker_cpus = assign_worker_cpus(available_cpus, worker_count)

    print(
        "Benchmark input: "
        f"implementation=mjx-jax-multiprocess precision={args.precision} "
        f"model={model_path}"
    )
    print(
        f"workers={worker_count} worker_cpus={list(worker_cpus)} "
        f"batch_per_worker={args.batch_per_worker} "
        f"total_environments={worker_count * args.batch_per_worker}"
    )
    print(
        f"warmup_steps={args.warmup_steps} timed_steps={args.steps}; "
        "each child is pinned before importing JAX"
    )

    context = mp.get_context("spawn")
    start_event = context.Event()
    ready_queue = context.Queue()
    result_queue = context.Queue()
    processes = [
        context.Process(
            target=_worker_main,
            args=(
                worker_id,
                cpu,
                str(model_path),
                args.precision,
                args.batch_per_worker,
                args.warmup_steps,
                args.steps,
                start_event,
                ready_queue,
                result_queue,
            ),
            name=f"mjx-cpu-{worker_id}",
        )
        for worker_id, cpu in enumerate(worker_cpus)
    ]

    try:
        for process in processes:
            process.start()
        ready = _receive_messages(ready_queue, worker_count, args.startup_timeout)
        errors = [message for message in ready if message["status"] == "error"]
        if errors:
            raise RuntimeError(errors[0]["traceback"])
        for message in sorted(ready, key=lambda item: item["worker"]):
            print(
                f"worker {message['worker']} ready on CPU {message['cpu']}: "
                f"warmup_compile_s={message['warmup_compile_s']:.3f} "
                f"timed_compile_s={message['timed_compile_s']:.3f}"
            )
        timestep = float(ready[0]["timestep"])

        start = time.perf_counter()
        start_event.set()
        results = _receive_messages(result_queue, worker_count, args.run_timeout)
        coordinator_wall_s = time.perf_counter() - start
        errors = [message for message in results if message["status"] == "error"]
        if errors:
            raise RuntimeError(errors[0]["traceback"])
    except BaseException:
        _stop_processes(processes)
        raise
    else:
        for process in processes:
            process.join(timeout=5.0)
        failed = [process for process in processes if process.exitcode != 0]
        if failed:
            raise RuntimeError(
                "worker process exit failures: "
                + ", ".join(f"{p.name}={p.exitcode}" for p in failed)
            )

    worker_times = [float(result["wall_s"]) for result in results]
    metrics = calculate_parallel_metrics(
        steps=args.steps,
        workers=worker_count,
        batch_per_worker=args.batch_per_worker,
        timestep=timestep,
        wall_s=max(worker_times),
    )
    finite_worlds = sum(int(result["finite_worlds"]) for result in results)

    print("\n=== Process-pinned MJX-JAX CPU ===")
    print(f"coordinator_wall_s: {coordinator_wall_s:.6f}")
    print(f"worker_wall_s_min: {min(worker_times):.6f}")
    print(f"worker_wall_s_median: {statistics.median(worker_times):.6f}")
    print(f"worker_wall_s_max: {max(worker_times):.6f}")
    print(f"trajectory_steps_per_second: {metrics.trajectory_steps_per_s:.3f}")
    print(f"aggregate_steps_per_second: {metrics.aggregate_steps_per_s:.3f}")
    print(f"time_per_global_step_us: {metrics.time_per_global_step_us:.3f}")
    print(f"realtime_factor_per_world: {metrics.realtime_factor_per_world:.3f}")
    total_worlds = worker_count * args.batch_per_worker
    print(f"finite_worlds: {finite_worlds}/{total_worlds}")
    return 0 if finite_worlds == total_worlds else 3


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (FileNotFoundError, RuntimeError, TimeoutError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
