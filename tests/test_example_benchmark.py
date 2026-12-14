import unittest
import sys
from tempfile import TemporaryDirectory
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmark"))
from example_benchmark import (
    Metric, Result, parse_metrics, render_report, update_readme,
)


class ExampleBenchmarkTests(unittest.TestCase):
    def test_parse_metrics_requires_both_sampled_results(self):
        output = "\n".join([
            "RTOSBENCH os=KokoOS metric=queue_pingpong_roundtrip "
            "median_cycles=100 p95_cycles=120 samples=64",
            "RTOSBENCH os=KokoOS metric=mutex_lock_unlock "
            "median_cycles=10 p95_cycles=12 samples=64",
        ])

        metrics = parse_metrics(output, "KokoOS")

        self.assertEqual(metrics["queue_pingpong_roundtrip"], Metric(100, 120))
        self.assertEqual(metrics["mutex_lock_unlock"], Metric(10, 12))

    def test_rejects_incomplete_or_wrong_sample_counts(self):
        with self.assertRaisesRegex(RuntimeError, "missing benchmark metrics"):
            parse_metrics(
                "RTOSBENCH os=KokoOS metric=mutex_lock_unlock "
                "median_cycles=10 p95_cycles=12 samples=64",
                "KokoOS",
            )

        with self.assertRaisesRegex(RuntimeError, "expected 64"):
            parse_metrics(
                "RTOSBENCH os=KokoOS metric=mutex_lock_unlock "
                "median_cycles=10 p95_cycles=12 samples=63",
                "KokoOS",
            )

    def test_report_distinguishes_flash_load_from_static_sram(self):
        metrics = {
            "queue_pingpong_roundtrip": Metric(100, 120),
            "mutex_lock_unlock": Metric(10, 12),
        }
        report = render_report(
            [Result("KokoOS", 1000, 20, 200, 1024, metrics)],
            {"QEMU": "test"},
        )

        self.assertIn("| KokoOS | 1,000 | 20 | 200 | 1,020 | 220 | 1,024 |", report)
        self.assertIn("emulator-specific", report)

    def test_readme_update_replaces_only_the_marked_block_and_preserves_crlf(self):
        with TemporaryDirectory() as temp_dir:
            readme = Path(temp_dir) / "README.md"
            readme.write_bytes(
                b"before\r\n<!-- RTOS_BENCHMARK_RESULTS_START -->\r\n"
                b"pending\r\n<!-- RTOS_BENCHMARK_RESULTS_END -->\r\nafter\r\n"
            )

            update_readme(readme, "### Results\n\n| RTOS |\n|---|\n| KokoOS |")

            updated = readme.read_bytes()
            self.assertIn(b"before\r\n", updated)
            self.assertIn(b"### Results\r\n\r\n| RTOS |\r\n|---|\r\n| KokoOS |", updated)
            self.assertIn(b"<!-- RTOS_BENCHMARK_RESULTS_END -->\r\nafter\r\n", updated)
            self.assertNotIn(b"pending", updated)


if __name__ == "__main__":
    unittest.main()
