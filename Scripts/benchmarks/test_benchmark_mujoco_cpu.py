import importlib.util
from pathlib import Path

import numpy as np
import pytest


SCRIPT = Path(__file__).parents[1] / "benchmark_mujoco_cpu.py"


def _load_module():
    spec = importlib.util.spec_from_file_location("benchmark_mujoco_cpu", SCRIPT)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


def test_raw_defaults_match_mjx_worker_benchmark():
    benchmark = _load_module()

    assert benchmark.DEFAULT_GO2_MODEL == Path(
        "/sata/assets/menagerie/mjcf/unitree_go2_deepmind/scene_mjx.xml"
    )
    assert benchmark.DEFAULT_RAW_STEPS == 20_000
    assert benchmark.DEFAULT_RAW_WARMUP_STEPS == 1_000


def test_expand_replay_holds_each_control_for_model_steps():
    benchmark = _load_module()
    controls = np.array([[1.0, 2.0], [3.0, 4.0]], dtype=np.float32)

    expanded = benchmark.expand_controls(
        controls,
        replay_timestep=0.02,
        model_timestep=0.005,
    )

    np.testing.assert_array_equal(
        expanded,
        np.array(
            [
                [1.0, 2.0],
                [1.0, 2.0],
                [1.0, 2.0],
                [1.0, 2.0],
                [3.0, 4.0],
                [3.0, 4.0],
                [3.0, 4.0],
                [3.0, 4.0],
            ],
            dtype=np.float64,
        ),
    )


def test_expand_replay_rejects_nonpositive_timestep():
    benchmark = _load_module()

    with pytest.raises(ValueError, match="timesteps must be positive"):
        benchmark.expand_controls(
            np.zeros((1, 1)),
            replay_timestep=0.02,
            model_timestep=0.0,
        )


def test_compile_command_links_bundled_mujoco(tmp_path):
    benchmark = _load_module()
    plugin_root = tmp_path / "plugin"
    source = plugin_root / "Scripts/benchmarks/mujoco_cpu_benchmark.cpp"
    output = plugin_root / "Intermediate/Benchmarks/mujoco_cpu_benchmark"

    command = benchmark.compile_command(plugin_root, source, output, "g++")

    install = plugin_root / "third_party/install/MuJoCo"
    assert command[:4] == ["g++", "-std=c++17", "-O3", "-DNDEBUG"]
    assert f"-I{install / 'include'}" in command
    assert f"-L{install / 'lib'}" in command
    assert f"-Wl,-rpath,{install / 'lib'}" in command
    assert command[-4:] == ["-lmujoco", "-pthread", "-o", str(output)]


def test_prepare_raw_trajectory_uses_qpos0_zero_velocity_and_fixed_ctrl():
    benchmark = _load_module()
    qpos0 = np.array([0.0, 0.0, 0.445, 1.0, 0.0])
    raw_ctrl = np.array([0.0, 0.25])

    qpos, qvel, controls = benchmark.prepare_raw_trajectory(
        qpos0=qpos0,
        nv=4,
        nu=2,
        steps=3,
        raw_ctrl=raw_ctrl,
    )

    np.testing.assert_array_equal(qpos, qpos0)
    np.testing.assert_array_equal(qvel, np.zeros(4))
    np.testing.assert_array_equal(
        controls,
        np.array([[0.0, 0.25], [0.0, 0.25], [0.0, 0.25]]),
    )


def test_prepare_raw_trajectory_rejects_wrong_control_width():
    benchmark = _load_module()

    with pytest.raises(ValueError, match="raw control length 3 does not match model nu=2"):
        benchmark.prepare_raw_trajectory(
            qpos0=np.zeros(5),
            nv=4,
            nu=2,
            steps=3,
            raw_ctrl=np.zeros(3),
        )


def test_parse_cpu_list_requires_distinct_nonnegative_ids():
    benchmark = _load_module()

    assert benchmark.parse_cpu_list("0,2,4") == (0, 2, 4)
    for value in ("", "0,", "-1", "0,0", "cpu0"):
        with pytest.raises(ValueError, match="CPU list"):
            benchmark.parse_cpu_list(value)


def test_select_physical_cpus_uses_one_thread_per_core():
    benchmark = _load_module()
    topology = [
        (0, 0, 0),
        (1, 0, 0),
        (2, 0, 1),
        (3, 0, 1),
        (4, 0, 2),
    ]

    assert benchmark.select_physical_cpus(topology, affinity={0, 1, 2, 3, 4}) == (
        0,
        2,
        4,
    )


def test_select_worker_cpus_rejects_oversubscription():
    benchmark = _load_module()

    assert benchmark.select_worker_cpus((0, 2, 4), 2) == (0, 2)
    with pytest.raises(ValueError, match="only 3 selected CPUs"):
        benchmark.select_worker_cpus((0, 2, 4), 4)


def test_runner_command_includes_optional_cpu_affinity():
    benchmark = _load_module()

    command = benchmark.build_runner_command(
        runner=Path("/tmp/runner"),
        model=Path("/tmp/scene.xml"),
        trajectory=Path("/tmp/trajectory.bin"),
        workers=2,
        noise_std=0.0,
        noise_rate=0.1,
        warmup_steps=1000,
        cpus=(0, 2),
    )

    assert command[-1] == "0,2"
