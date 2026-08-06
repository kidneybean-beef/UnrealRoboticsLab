#!/usr/bin/env python3
"""Benchmark URLab's bundled CPU MuJoCo independently from Unreal Engine."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

import numpy as np


PLUGIN_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_MJWARP_ROOT = Path("/sata/axin/mujoco_warp")
DEFAULT_MENAGERIE_ROOT = Path("/sata/assets/menagerie/mujoco_menagerie")
DEFAULT_GO2_MODEL = Path(
    "/sata/assets/menagerie/mjcf/unitree_go2_deepmind/scene_mjx.xml"
)
DEFAULT_RAW_STEPS = 20_000
DEFAULT_RAW_WARMUP_STEPS = 1_000
TRAJECTORY_MAGIC = b"MJCPUB01"


def parse_cpu_list(value: str) -> tuple[int, ...]:
    parts = value.split(",")
    try:
        cpus = tuple(int(part.strip()) for part in parts)
    except ValueError as exc:
        raise ValueError(
            "CPU list must contain distinct comma-separated nonnegative integers"
        ) from exc
    if (
        not value
        or any(not part.strip() for part in parts)
        or any(cpu < 0 for cpu in cpus)
        or len(set(cpus)) != len(cpus)
    ):
        raise ValueError(
            "CPU list must contain distinct comma-separated nonnegative integers"
        )
    return cpus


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


def select_physical_cpus(
    topology: list[tuple[int, int, int]],
    *,
    affinity: set[int],
) -> tuple[int, ...]:
    selected: list[int] = []
    seen_cores: set[tuple[int, int]] = set()
    for cpu, package, core in sorted(topology):
        physical_core = (package, core)
        if cpu in affinity and physical_core not in seen_cores:
            selected.append(cpu)
            seen_cores.add(physical_core)
    return tuple(selected)


def select_worker_cpus(cpus: tuple[int, ...], workers: int) -> tuple[int, ...]:
    if workers <= 0:
        raise ValueError("--workers must be positive")
    if workers > len(cpus):
        raise ValueError(
            f"requested {workers} workers but only {len(cpus)} selected CPUs "
            "are available"
        )
    return cpus[:workers]


def expand_controls(
    controls: np.ndarray,
    *,
    replay_timestep: float,
    model_timestep: float,
) -> np.ndarray:
    """Hold each replay command for the corresponding MuJoCo physics steps."""
    if replay_timestep <= 0.0 or model_timestep <= 0.0:
        raise ValueError("timesteps must be positive")
    decimation = max(1, round(replay_timestep / model_timestep))
    return np.repeat(np.asarray(controls, dtype=np.float64), decimation, axis=0)


def compile_command(
    plugin_root: Path,
    source: Path,
    output: Path,
    compiler: str,
) -> list[str]:
    install = plugin_root / "third_party/install/MuJoCo"
    return [
        compiler,
        "-std=c++17",
        "-O3",
        "-DNDEBUG",
        f"-I{install / 'include'}",
        str(source),
        f"-L{install / 'lib'}",
        f"-Wl,-rpath,{install / 'lib'}",
        "-lmujoco",
        "-pthread",
        "-o",
        str(output),
    ]


def _require_path(path: Path, description: str) -> Path:
    if not path.exists():
        raise FileNotFoundError(f"{description} not found: {path}")
    return path


def _stage_g1_scene(mjwarp_root: Path, menagerie_root: Path, stage: Path) -> tuple[Path, Path]:
    benchmark = mjwarp_root / "benchmarks/unitree_g1"
    mesh_source = menagerie_root / "unitree_g1/assets"
    _require_path(benchmark / "scene_flat.xml", "MuJoCo Warp G1 scene")
    _require_path(benchmark / "unitree_g1_mjlab.xml", "MuJoCo Warp G1 model")
    _require_path(benchmark / "shuffle_dance.npz", "MuJoCo Warp G1 replay")
    _require_path(mesh_source, "MuJoCo Menagerie G1 assets")

    stage.mkdir(parents=True, exist_ok=True)
    for filename in ("scene_flat.xml", "unitree_g1_mjlab.xml"):
        shutil.copy2(benchmark / filename, stage / filename)

    assets = stage / "assets"
    if assets.is_symlink() and assets.resolve() != mesh_source.resolve():
        assets.unlink()
    elif assets.exists() and not assets.is_symlink():
        raise RuntimeError(f"staged assets path is not a symlink: {assets}")
    if not assets.exists():
        assets.symlink_to(mesh_source, target_is_directory=True)

    return stage / "scene_flat.xml", benchmark / "shuffle_dance.npz"


def _load_model(model_path: Path):
    try:
        import mujoco
    except ImportError as exc:
        raise RuntimeError(
            "the launcher requires the MuJoCo Python package to inspect the model; "
            "run it with the urlab conda environment"
        ) from exc

    return mujoco.MjModel.from_xml_path(str(model_path))


def prepare_raw_trajectory(
    *,
    qpos0: np.ndarray,
    nv: int,
    nu: int,
    steps: int,
    raw_ctrl: np.ndarray,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Create a deterministic fixed-control trajectory from the model default state."""
    if steps <= 0:
        raise ValueError("steps must be positive")
    control = np.asarray(raw_ctrl, dtype=np.float64)
    if control.shape != (nu,):
        raise ValueError(f"raw control length {control.size} does not match model nu={nu}")
    return (
        np.asarray(qpos0, dtype=np.float64).copy(),
        np.zeros(nv, dtype=np.float64),
        np.repeat(control[np.newaxis, :], steps, axis=0),
    )


def _prepare_trajectory(
    replay_path: Path,
    *,
    nq: int,
    nv: int,
    nu: int,
    model_timestep: float,
    step_limit: int | None,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    with np.load(replay_path) as replay:
        for field in ("ctrl", "qpos", "qvel", "times"):
            if field not in replay:
                raise ValueError(f"replay is missing required field: {field}")
        controls = replay["ctrl"]
        qpos = replay["qpos"][0]
        qvel = replay["qvel"][0]
        times = replay["times"]

    if controls.ndim != 2 or controls.shape[1] != nu:
        raise ValueError(f"replay ctrl shape {controls.shape} does not match model nu={nu}")
    if qpos.shape != (nq,):
        raise ValueError(f"replay qpos shape {qpos.shape} does not match model nq={nq}")
    if qvel.shape != (nv,):
        raise ValueError(f"replay qvel shape {qvel.shape} does not match model nv={nv}")
    replay_timestep = float(times[1] - times[0]) if len(times) > 1 else model_timestep
    expanded = expand_controls(
        controls,
        replay_timestep=replay_timestep,
        model_timestep=model_timestep,
    )
    if step_limit is not None:
        if step_limit <= 0:
            raise ValueError("--steps must be positive")
        expanded = expanded[:step_limit]
    return (
        np.asarray(qpos, dtype=np.float64),
        np.asarray(qvel, dtype=np.float64),
        np.ascontiguousarray(expanded, dtype=np.float64),
    )


def _write_trajectory(
    path: Path,
    qpos: np.ndarray,
    qvel: np.ndarray,
    controls: np.ndarray,
) -> None:
    with path.open("wb") as stream:
        stream.write(
            struct.pack(
                "<8sIIII",
                TRAJECTORY_MAGIC,
                qpos.size,
                qvel.size,
                controls.shape[1],
                controls.shape[0],
            )
        )
        stream.write(qpos.astype("<f8", copy=False).tobytes())
        stream.write(qvel.astype("<f8", copy=False).tobytes())
        stream.write(controls.astype("<f8", copy=False).tobytes())


def _build_runner(
    plugin_root: Path,
    compiler: str,
    *,
    rebuild: bool,
) -> Path:
    source = plugin_root / "Scripts/benchmarks/mujoco_cpu_benchmark.cpp"
    output = plugin_root / "Intermediate/Benchmarks/mujoco_cpu_benchmark"
    install = plugin_root / "third_party/install/MuJoCo"
    _require_path(source, "CPU benchmark source")
    _require_path(install / "include/mujoco/mujoco.h", "bundled MuJoCo headers")
    _require_path(install / "lib/libmujoco.so", "bundled MuJoCo library")
    output.parent.mkdir(parents=True, exist_ok=True)

    stale = (
        rebuild
        or not output.exists()
        or output.stat().st_mtime < source.stat().st_mtime
        or output.stat().st_mtime < (install / "lib/libmujoco.so.3.10.0").stat().st_mtime
    )
    if stale:
        command = compile_command(plugin_root, source, output, compiler)
        print("Building standalone CPU benchmark:", flush=True)
        print("  " + " ".join(command), flush=True)
        subprocess.run(command, check=True)
    return output


def _run_profile(
    runner: Path,
    model: Path,
    trajectory: Path,
    *,
    workers: int,
    noise_std: float,
    noise_rate: float,
    warmup_steps: int,
    label: str,
    cpus: tuple[int, ...] | None = None,
) -> None:
    print(
        f"\n=== {label} ({workers} worker{'s' if workers != 1 else ''}) ===",
        flush=True,
    )
    subprocess.run(
        build_runner_command(
            runner=runner,
            model=model,
            trajectory=trajectory,
            workers=workers,
            noise_std=noise_std,
            noise_rate=noise_rate,
            warmup_steps=warmup_steps,
            cpus=cpus,
        ),
        check=True,
    )


def build_runner_command(
    *,
    runner: Path,
    model: Path,
    trajectory: Path,
    workers: int,
    noise_std: float,
    noise_rate: float,
    warmup_steps: int,
    cpus: tuple[int, ...] | None = None,
) -> list[str]:
    command = [
        str(runner),
        str(model),
        str(trajectory),
        str(workers),
        str(noise_std),
        str(noise_rate),
        str(warmup_steps),
    ]
    if cpus is not None:
        if len(cpus) != workers:
            raise ValueError("CPU list length must match worker count")
        command.append(",".join(str(cpu) for cpu in cpus))
    return command


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Benchmark URLab's bundled CPU MuJoCo with either deterministic "
            "Go2 raw control or the MuJoCo Warp G1 replay."
        )
    )
    parser.add_argument(
        "--profile",
        choices=("go2-raw", "g1-replay"),
        default="go2-raw",
        help="benchmark workload (default: go2-raw)",
    )
    parser.add_argument(
        "--model",
        type=Path,
        help="model override for go2-raw (default: DeepMind Go2 scene_mjx.xml)",
    )
    parser.add_argument("--mjwarp-root", type=Path, default=DEFAULT_MJWARP_ROOT)
    parser.add_argument("--menagerie-root", type=Path, default=DEFAULT_MENAGERIE_ROOT)
    parser.add_argument(
        "--mode",
        choices=("both", "single", "aggregate"),
        default="both",
        help="run one CPU worker, all configured workers, or both (default: both)",
    )
    parser.add_argument(
        "--workers",
        type=int,
        default=os.cpu_count() or 1,
        help="parallel independent CPU rollouts for aggregate mode",
    )
    affinity = parser.add_mutually_exclusive_group()
    affinity.add_argument(
        "--pin-physical-cores",
        action="store_true",
        help="pin each worker to a distinct automatically selected physical core",
    )
    affinity.add_argument(
        "--cpu-list",
        help="pin workers to explicit logical CPU IDs, for example 0,2,4,6",
    )
    parser.add_argument(
        "--steps",
        type=int,
        help=(
            f"timed physics steps per worker (raw default: {DEFAULT_RAW_STEPS}; "
            "replay default: full replay)"
        ),
    )
    parser.add_argument(
        "--warmup-steps",
        type=int,
        help=(
            "untimed steps before measurement "
            f"(raw default: {DEFAULT_RAW_WARMUP_STEPS}; replay default: 1)"
        ),
    )
    parser.add_argument(
        "--noise-std",
        type=float,
        help="control noise standard deviation (raw default: 0; replay: 0.01)",
    )
    parser.add_argument("--noise-rate", type=float, default=0.1)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "g++"))
    parser.add_argument("--rebuild", action="store_true")
    return parser.parse_args()


def main() -> int:
    args = _parse_args()
    if args.workers <= 0:
        raise ValueError("--workers must be positive")
    noise_std = args.noise_std
    if noise_std is None:
        noise_std = 0.0 if args.profile == "go2-raw" else 0.01
    if noise_std < 0.0:
        raise ValueError("--noise-std must be nonnegative")
    if args.noise_rate <= 0.0:
        raise ValueError("--noise-rate must be positive")
    warmup_steps = args.warmup_steps
    if warmup_steps is None:
        warmup_steps = DEFAULT_RAW_WARMUP_STEPS if args.profile == "go2-raw" else 1
    if warmup_steps < 0:
        raise ValueError("--warmup-steps must be nonnegative")

    selected_cpus: tuple[int, ...] | None = None
    if args.cpu_list:
        selected_cpus = parse_cpu_list(args.cpu_list)
        unavailable = set(selected_cpus) - set(os.sched_getaffinity(0))
        if unavailable:
            raise ValueError(f"CPU IDs are outside process affinity: {sorted(unavailable)}")
    elif args.pin_physical_cores:
        affinity = set(os.sched_getaffinity(0))
        selected_cpus = select_physical_cpus(
            _read_cpu_topology(affinity),
            affinity=affinity,
        )

    replay_path = None
    if args.profile == "go2-raw":
        model_path = _require_path(args.model or DEFAULT_GO2_MODEL, "Go2 model")
    else:
        if args.model is not None:
            raise ValueError("--model is only supported with --profile go2-raw")
        stage = PLUGIN_ROOT / "Intermediate/Benchmarks/unitree_g1_flat"
        model_path, replay_path = _stage_g1_scene(
            args.mjwarp_root,
            args.menagerie_root,
            stage,
        )

    model = _load_model(model_path)
    nq, nv, nu = model.nq, model.nv, model.nu
    timestep = float(model.opt.timestep)
    if args.profile == "go2-raw":
        qpos, qvel, controls = prepare_raw_trajectory(
            qpos0=model.qpos0,
            nv=nv,
            nu=nu,
            steps=args.steps or DEFAULT_RAW_STEPS,
            raw_ctrl=np.zeros(nu),
        )
    else:
        assert replay_path is not None
        qpos, qvel, controls = _prepare_trajectory(
            replay_path,
            nq=nq,
            nv=nv,
            nu=nu,
            model_timestep=timestep,
            step_limit=args.steps,
        )
    runner = _build_runner(PLUGIN_ROOT, args.compiler, rebuild=args.rebuild)

    print(
        "Benchmark input: "
        f"profile={args.profile} model={model_path} dt={timestep:g}s "
        f"nq={nq} nv={nv} nu={nu} steps={len(controls)} "
        f"warmup_steps={warmup_steps}"
        + (f" replay={replay_path}" if replay_path else " raw_ctrl=zeros"),
        flush=True,
    )
    print(
        "Timed work excludes model loading, allocation, replay preparation, "
        "compilation, and all warmup steps.",
        flush=True,
    )

    with tempfile.TemporaryDirectory(prefix="urlab-mujoco-cpu-") as temp:
        trajectory = Path(temp) / "trajectory.bin"
        _write_trajectory(trajectory, qpos, qvel, controls)
        if args.mode in ("both", "single"):
            single_cpu = (
                select_worker_cpus(selected_cpus, 1) if selected_cpus else None
            )
            _run_profile(
                runner,
                model_path,
                trajectory,
                workers=1,
                noise_std=noise_std,
                noise_rate=args.noise_rate,
                warmup_steps=warmup_steps,
                label="single-core throughput",
                cpus=single_cpu,
            )
        if args.mode in ("both", "aggregate"):
            worker_cpus = (
                select_worker_cpus(selected_cpus, args.workers)
                if selected_cpus
                else None
            )
            _run_profile(
                runner,
                model_path,
                trajectory,
                workers=args.workers,
                noise_std=noise_std,
                noise_rate=args.noise_rate,
                warmup_steps=warmup_steps,
                label="aggregate CPU throughput",
                cpus=worker_cpus,
            )
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (FileNotFoundError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        sys.exit(1)
