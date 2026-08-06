import importlib.util
from pathlib import Path

import pytest


SCRIPT = Path(__file__).parents[1] / "benchmark_mujoco_warp.py"


def _load_module():
    spec = importlib.util.spec_from_file_location("benchmark_mujoco_warp", SCRIPT)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


def test_defaults_match_native_and_mjx_benchmarks():
    benchmark = _load_module()

    assert benchmark.DEFAULT_MODEL == Path(
        "/sata/assets/menagerie/mjcf/unitree_go2_deepmind/scene_mjx.xml"
    )
    assert benchmark.DEFAULT_STEPS == 20_000
    assert benchmark.DEFAULT_WARMUP_STEPS == 1_000


def test_parse_batch_sizes_preserves_order_and_removes_duplicates():
    benchmark = _load_module()

    assert benchmark.parse_batch_sizes("1, 8,1,32") == (1, 8, 32)


@pytest.mark.parametrize("value", ["", "0", "1,-2", "one", "1,"])
def test_parse_batch_sizes_rejects_invalid_values(value):
    benchmark = _load_module()

    with pytest.raises(ValueError, match="batch sizes"):
        benchmark.parse_batch_sizes(value)


def test_calculate_metrics_distinguishes_trajectory_and_aggregate_throughput():
    benchmark = _load_module()

    metrics = benchmark.calculate_metrics(
        steps=20_000,
        batch_size=8,
        timestep=0.002,
        wall_s=4.0,
    )

    assert metrics.trajectory_steps_per_s == pytest.approx(5_000.0)
    assert metrics.aggregate_steps_per_s == pytest.approx(40_000.0)
    assert metrics.time_per_batch_step_us == pytest.approx(200.0)
    assert metrics.realtime_factor_per_world == pytest.approx(10.0)


def test_calculate_metrics_rejects_nonpositive_inputs():
    benchmark = _load_module()

    with pytest.raises(ValueError, match="positive"):
        benchmark.calculate_metrics(
            steps=0,
            batch_size=1,
            timestep=0.002,
            wall_s=1.0,
        )
