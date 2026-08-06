import importlib.util
from pathlib import Path

import pytest


SCRIPT = Path(__file__).parents[1] / "benchmark_mjx_cpu_workers.py"


def _load_module():
    spec = importlib.util.spec_from_file_location("benchmark_mjx_cpu_workers", SCRIPT)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


def test_parse_cpu_list_preserves_order_and_rejects_duplicates():
    benchmark = _load_module()

    assert benchmark.parse_cpu_list("0,4,8") == (0, 4, 8)
    with pytest.raises(ValueError, match="CPU list"):
        benchmark.parse_cpu_list("0,4,0")


@pytest.mark.parametrize("value", ["", "-1", "0,", "cpu0"])
def test_parse_cpu_list_rejects_invalid_values(value):
    benchmark = _load_module()

    with pytest.raises(ValueError, match="CPU list"):
        benchmark.parse_cpu_list(value)


def test_select_physical_cpus_uses_one_logical_cpu_per_core():
    benchmark = _load_module()
    topology = [
        (0, 0, 0),
        (1, 0, 0),
        (2, 0, 4),
        (3, 0, 4),
        (4, 0, 8),
    ]

    selected = benchmark.select_physical_cpus(topology, affinity={0, 1, 2, 3, 4})

    assert selected == (0, 2, 4)


def test_assign_worker_cpus_rejects_more_workers_than_selected_cores():
    benchmark = _load_module()

    assert benchmark.assign_worker_cpus((0, 2, 4), 2) == (0, 2)
    with pytest.raises(ValueError, match="only 3 CPU cores"):
        benchmark.assign_worker_cpus((0, 2, 4), 4)


def test_parallel_metrics_include_workers_and_local_batches():
    benchmark = _load_module()

    metrics = benchmark.calculate_parallel_metrics(
        steps=1_000,
        workers=4,
        batch_per_worker=2,
        timestep=0.002,
        wall_s=0.5,
    )

    assert metrics.trajectory_steps_per_s == pytest.approx(2_000.0)
    assert metrics.aggregate_steps_per_s == pytest.approx(16_000.0)
    assert metrics.time_per_global_step_us == pytest.approx(500.0)
    assert metrics.realtime_factor_per_world == pytest.approx(4.0)
